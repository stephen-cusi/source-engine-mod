//======177== (C) Copyright 1999, 2000 Valve, L.L.C. All rights reserved. ========
//
// The copyright to the contents herein is the property of Valve, L.L.C.
// The contents may be used and/or copied only with the written permission of
// Valve, L.L.C., or in accordance with the terms and conditions stipulated in
// the agreement/contract under which the contents have been supplied.
//
// Purpose: 
//
// $Workfile:     $
// $Date:         $
// $NoKeywords: $
//=============================================================================
#include "quakedef.h"
#include "filesystem_engine.h"
#include "server.h"
#include "master.h"
#include "proto_oob.h"
#include "host.h"
#include "eiface.h"
#include "server.h"
#include "utlmap.h"
#ifdef _WIN32
#include "winlite.h"
#include <winsock2.h>
#include <iphlpapi.h>
#ifdef SetPort
#undef SetPort
#endif
#pragma comment( lib, "iphlpapi.lib" )
#else
#if !defined( __ANDROID__ ) || ( defined( __ANDROID_API__ ) && __ANDROID_API__ >= 24 )
#include <ifaddrs.h>
#else
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include <net/if.h>
#include <netinet/in.h>
#endif

extern ConVar sv_tags;
extern ConVar sv_lan;

#define RETRY_INFO_REQUEST_TIME 0.4 // seconds
#define MASTER_RESPONSE_TIMEOUT 1.5 // seconds
#define INFO_REQUEST_TIMEOUT 5.0 // seconds

// LAN list: how long we keep listening for broadcast replies, and how long the
// list may stay quiet before we consider the sweep finished
#define LAN_REFRESH_TIMEOUT 2.0 // seconds
#define LAN_QUIET_TIMEOUT 0.5 // seconds

// Address list (favorites/history/direct queries): retry delay and total window
#define ADDR_REFRESH_TIMEOUT 3.0 // seconds
#define ADDR_QUIET_TIMEOUT 0.6 // seconds

// Valve Source S2A_INFO_SRC ('I') Extra Data Flag (EDF) wire bitmask.
// Kept distinct from S2A_EXTRA_DATA_HAS_GAMETAG_DATA (0x01) in iserversinfo.h.
#define SOURCE_A2S_EDF_PORT      0x80
#define SOURCE_A2S_EDF_STEAMID   0x10
#define SOURCE_A2S_EDF_SOURCETV  0x40
#define SOURCE_A2S_EDF_KEYWORDS  0x20
#define SOURCE_A2S_EDF_GAMEID    0x01
#define S2A_PLAYER               'D'

static const uint16 s_LANQueryPorts[] =
{
	27015, 27016, 27017, 27018, 27019, 27020,
	26900, 26901, 26902, 26903, 26904, 26905,
	4242 // RDKF
};

static int ParseSourceServerVersion( const char *pszVersion )
{
	if ( !pszVersion || !pszVersion[0] )
		return 0;

	char szDigits[16];
	int nOut = 0;
	for ( const char *p = pszVersion; *p && nOut < (int)sizeof( szDigits ) - 1; ++p )
	{
		if ( *p >= '0' && *p <= '9' )
			szDigits[nOut++] = *p;
		else if ( *p != '.' )
			break;
	}
	szDigits[nOut] = '\0';
	return nOut > 0 ? V_atoi( szDigits ) : 0;
}

static void AddUniqueBroadcastAdr( CUtlVector<netadr_t> &out, const netadr_t &adr )
{
	for ( int i = 0; i < out.Count(); ++i )
	{
		if ( out[i].GetType() == adr.GetType() &&
			 out[i].GetIPNetworkByteOrder() == adr.GetIPNetworkByteOrder() &&
			 out[i].GetPort() == adr.GetPort() )
		{
			return;
		}
	}
	out.AddToTail( adr );
}

static void CollectLANBroadcastAddresses( CUtlVector<netadr_t> &out, uint16 port )
{
	// Always include limited broadcast (255.255.255.255)
	netadr_t limited;
	limited.SetType( NA_BROADCAST );
	limited.SetIP( 0xFFFFFFFF );
	limited.SetPort( port );
	AddUniqueBroadcastAdr( out, limited );

#ifdef _WIN32
	ULONG ulSize = 0;
	if ( GetIpAddrTable( NULL, &ulSize, FALSE ) == ERROR_INSUFFICIENT_BUFFER && ulSize > 0 )
	{
		CUtlMemory<byte> mem;
		mem.EnsureCapacity( ulSize );
		PMIB_IPADDRTABLE pTable = reinterpret_cast<PMIB_IPADDRTABLE>( mem.Base() );
		if ( GetIpAddrTable( pTable, &ulSize, FALSE ) == NO_ERROR )
		{
			for ( DWORD i = 0; i < pTable->dwNumEntries; ++i )
			{
				const MIB_IPADDRROW &row = pTable->table[i];
				if ( row.dwAddr == 0 || row.dwMask == 0 || row.dwMask == 0xFFFFFFFF )
					continue;
				uint32 ipHost = ntohl( row.dwAddr );
				if ( ( ipHost >> 24 ) == 127 )
					continue;
				uint32 bcastNet = ( row.dwAddr & row.dwMask ) | ~row.dwMask;
				uint32 bcastHost = ntohl( bcastNet );
				if ( bcastHost == 0 || bcastHost == 0xFFFFFFFF )
					continue;

				netadr_t directed;
				directed.SetType( NA_IP );
				directed.SetIP( bcastHost );
				directed.SetPort( port );
				AddUniqueBroadcastAdr( out, directed );
			}
		}
	}
#elif !defined( __ANDROID__ ) || ( defined( __ANDROID_API__ ) && __ANDROID_API__ >= 24 )
	struct ifaddrs *ifap = NULL;
	if ( getifaddrs( &ifap ) == 0 && ifap )
	{
		for ( struct ifaddrs *ifa = ifap; ifa != NULL; ifa = ifa->ifa_next )
		{
			if ( !ifa->ifa_addr || !ifa->ifa_netmask )
				continue;
			if ( ifa->ifa_addr->sa_family != AF_INET )
				continue;
			if ( !( ifa->ifa_flags & IFF_UP ) || ( ifa->ifa_flags & IFF_LOOPBACK ) )
				continue;
			uint32 addrNet = reinterpret_cast<struct sockaddr_in *>( ifa->ifa_addr )->sin_addr.s_addr;
			uint32 maskNet = reinterpret_cast<struct sockaddr_in *>( ifa->ifa_netmask )->sin_addr.s_addr;
			if ( addrNet == 0 || maskNet == 0 || maskNet == 0xFFFFFFFF )
				continue;
			uint32 bcastHost = ntohl( ( addrNet & maskNet ) | ~maskNet );
			if ( bcastHost == 0 || bcastHost == 0xFFFFFFFF )
				continue;

			netadr_t directed;
			directed.SetType( NA_IP );
			directed.SetIP( bcastHost );
			directed.SetPort( port );
			AddUniqueBroadcastAdr( out, directed );
		}
		freeifaddrs( ifap );
	}
#else
	int fd = socket( AF_INET, SOCK_DGRAM, 0 );
	if ( fd >= 0 )
	{
		struct ifreq ifrBuf[32];
		struct ifconf ifc;
		memset( &ifc, 0, sizeof( ifc ) );
		ifc.ifc_len = sizeof( ifrBuf );
		ifc.ifc_buf = reinterpret_cast<char *>( ifrBuf );
		if ( ioctl( fd, SIOCGIFCONF, &ifc ) == 0 && ifc.ifc_len > 0 )
		{
			const int nEntries = ifc.ifc_len / static_cast<int>( sizeof( struct ifreq ) );
			for ( int i = 0; i < nEntries; ++i )
			{
				const struct ifreq &entry = ifrBuf[i];
				if ( entry.ifr_addr.sa_family != AF_INET )
					continue;
				uint32 addrNet = reinterpret_cast<const struct sockaddr_in *>( &entry.ifr_addr )->sin_addr.s_addr;
				if ( addrNet == 0 )
					continue;

				struct ifreq req;
				memset( &req, 0, sizeof( req ) );
				V_strncpy( req.ifr_name, entry.ifr_name, sizeof( req.ifr_name ) );
				if ( ioctl( fd, SIOCGIFFLAGS, &req ) != 0 )
					continue;
				if ( !( req.ifr_flags & IFF_UP ) || ( req.ifr_flags & IFF_LOOPBACK ) )
					continue;

				if ( ioctl( fd, SIOCGIFNETMASK, &req ) != 0 )
					continue;
				uint32 maskNet = reinterpret_cast<const struct sockaddr_in *>( &req.ifr_netmask )->sin_addr.s_addr;
				if ( maskNet == 0 || maskNet == 0xFFFFFFFF )
					continue;

				uint32 bcastHost = ntohl( ( addrNet & maskNet ) | ~maskNet );
				if ( bcastHost == 0 || bcastHost == 0xFFFFFFFF )
					continue;

				netadr_t directed;
				directed.SetType( NA_IP );
				directed.SetIP( bcastHost );
				directed.SetPort( port );
				AddUniqueBroadcastAdr( out, directed );
			}
		}
		close( fd );
	}
#endif
}

static char g_MasterServers[][64] =
{
	"185.192.97.130:27010",
	"168.138.92.21:27016",
	"135.125.188.162:27010"
};

#ifdef DEDICATED
#define IsLan() false
#else
#define IsLan() sv_lan.GetInt()
#endif

//-----------------------------------------------------------------------------
// Purpose: List of master servers and some state info about them
//-----------------------------------------------------------------------------
typedef struct adrlist_s
{
	// Next master in chain
	struct adrlist_s	*next;
	// Challenge request sent to master
	qboolean			heartbeatwaiting;
	// Challenge request send time
	float				heartbeatwaitingtime; 
	// Last one is Main master
	int					heartbeatchallenge;
	// Time we sent last heartbeat
	double				last_heartbeat;
	// Master server address
	netadr_t			adr;
} adrlist_t;

//-----------------------------------------------------------------------------
// Purpose: Implements the master server interface
//-----------------------------------------------------------------------------
class CMaster : public IMaster, public IServersInfo
{
public:
	CMaster( void );
	virtual ~CMaster( void );

	// Heartbeat functions.
	void Init( void );
	void Shutdown( void );
	// Sets up master address
	void ShutdownConnection(void);
	void SendHeartbeat( struct adrlist_s *p );
	void AddServer( struct netadr_s *adr );
	void UseDefault ( void );
	void CheckHeartbeat (void);
	void RespondToHeartbeatChallenge( netadr_t &from, bf_read &msg );
	void PingServer( netadr_t &svadr );

	void ProcessConnectionlessPacket( netpacket_t *packet );

	void AddMaster_f( const CCommand &args );
	void Heartbeat_f( void );

	void RunFrame();
	void RetryServersInfoRequest();

	void ReplyInfo( const netadr_t &adr, uint sequence );
	void ReplySourceInfo( const netadr_t &adr );
	newgameserver_t &ProcessInfo( bf_read &buf );
	newgameserver_t *ProcessSourceInfo( bf_read &buf, uint16 *pOutGamePort );
	void SendA2SInfoQuery( const netadr_t &adr, bool bHasChallenge = false, int32 nChallenge = 0 );
	bool MatchesGameFilter( const newgameserver_t &server ) const;

	// SeversInfo
	void RequestInternetServerList( const char *gamedir, IServerListResponse *response );
	void RequestLANServerList( const char *gamedir, IServerListResponse *response );
	void RequestServerListByAddress( const netadr_t *pAdrs, int nCount, IServerListResponse *response );
	void PingServer( const netadr_t &adr, IServerPingResponse *response );
	void RequestPlayerList( const netadr_t &adr, IServerPlayersResponse *response );
	void CancelPlayerRequest();
	void StopAddressRefresh();
	void AddServerAddresses( netadr_t **adr, int count );
	void RequestServerInfo( const netadr_t &adr );
	void RequestServerInfoByAddress( const netadr_t &adr );
	void StopRefresh();

	// Replaces the built-in master list with cfg/masterservers.txt once
	void LoadCustomMasterList();

private:
	// List of known master servers
	adrlist_t *m_pMasterAddresses;

	bool m_bInitialized;
	bool m_bRefreshing;

	int m_iServersResponded;

	// LAN sweep state (drives completion inside RunFrame)
	bool m_bLANRefreshing;
	double m_flLANLastResponseTime;

	// Address-list session state (favorites/history/direct connect)
	bool m_bAddrRefreshing;
	IServerListResponse *m_addrListResponse;
	int m_iAddrServersResponded;
	double m_flAddrStartTime;
	double m_flAddrRetryTime;
	double m_flAddrLastResponseTime;
	CUtlMap<netadr_t, bool> m_addrServers;
	CUtlMap<uint, double> m_addrRequestTime;

	// Single-server ping (game info dialog)
	bool m_bLoadedCustomMasterList;
	IServerPingResponse *m_pingResponse;
	uint m_iPingSequence;
	netadr_t m_pingAdr;
	double m_flPingStartTime;

	// Single-server player list (game info dialog)
	IServerPlayersResponse *m_playerResponse;
	netadr_t m_playerAdr;
	uint m_iPlayerSequence;
	double m_flPlayerStartTime;

	double m_flStartRequestTime;
	double m_flRetryRequestTime;
	double m_flMasterRequestTime;

	uint m_iInfoSequence;
	char m_szGameDir[256];

	// If nomaster is true, the server will not send heartbeats to the master server
	bool	m_bNoMasters;

	CUtlMap<netadr_t, bool> m_serverAddresses;
	CUtlMap<uint, double> m_serversRequestTime;

	// A2S_INFO / S2C_CHALLENGE tracking
	CUtlMap<netadr_t, double> m_a2sRequestTime;
	CUtlMap<netadr_t, bool> m_a2sChallenged;
	CUtlMap<netadr_t, bool> m_lanResponded;

	IServerListResponse *m_serverListResponse;
};

static CMaster s_MasterServer;
IMaster *master = (IMaster *)&s_MasterServer;

IServersInfo *g_pServersInfo = (IServersInfo*)&s_MasterServer;

EXPOSE_SINGLE_INTERFACE_GLOBALVAR( CMaster, IServersInfo, SERVERLIST_INTERFACE_VERSION, s_MasterServer );

#define	HEARTBEAT_SECONDS	140.0

//-----------------------------------------------------------------------------
// Purpose: Constructor
//-----------------------------------------------------------------------------
CMaster::CMaster( void )
{
	m_pMasterAddresses	= NULL;
	m_bNoMasters		= false;
	m_bInitialized = false;
	m_iServersResponded = 0;

	m_serverListResponse = NULL;
	SetDefLessFunc( m_serverAddresses );
	SetDefLessFunc( m_serversRequestTime );
	SetDefLessFunc( m_a2sRequestTime );
	SetDefLessFunc( m_a2sChallenged );
	SetDefLessFunc( m_lanResponded );
	m_bRefreshing = false;
	m_iInfoSequence = 1;

	m_bLANRefreshing = false;
	m_flLANLastResponseTime = 0.0;

	m_bAddrRefreshing = false;
	m_addrListResponse = NULL;
	m_iAddrServersResponded = 0;
	m_flAddrStartTime = 0.0;
	m_flAddrRetryTime = 0.0;
	m_flAddrLastResponseTime = 0.0;
	SetDefLessFunc( m_addrServers );
	SetDefLessFunc( m_addrRequestTime );

	m_bLoadedCustomMasterList = false;
	m_pingResponse = NULL;
	m_iPingSequence = 0;
	m_flPingStartTime = 0.0;

	m_playerResponse = NULL;
	m_iPlayerSequence = 0;
	m_flPlayerStartTime = 0.0;

	Init();
}

CMaster::~CMaster( void )
{
}

void CMaster::RunFrame()
{
	CheckHeartbeat();

	double flTime = Plat_FloatTime();

	// LAN sweep: finishes once the query window expires or the list goes quiet
	if( m_bLANRefreshing )
	{
		bool bTimedOut = ( m_flStartRequestTime < flTime - LAN_REFRESH_TIMEOUT );
		bool bQuiet = ( m_flLANLastResponseTime != 0.0 &&
			m_flLANLastResponseTime < flTime - LAN_QUIET_TIMEOUT );

		if( bTimedOut || bQuiet )
		{
			m_bLANRefreshing = false;
			if( m_serverListResponse )
			{
				IServerListResponse *pResponse = m_serverListResponse;
				m_serverListResponse = NULL;
				pResponse->RefreshComplete( NServerResponse::nServerResponded );
			}
		}
	}

	// Address-list session (favorites/history/direct connect)
	if( m_bAddrRefreshing )
	{
		bool bTimedOut = ( m_flAddrStartTime < flTime - ADDR_REFRESH_TIMEOUT );
		bool bAllAnswered = ( m_iAddrServersResponded >= m_addrServers.Count() && m_addrServers.Count() > 0 );
		bool bQuiet = ( m_iAddrServersResponded > 0 && m_flAddrLastResponseTime < flTime - ADDR_QUIET_TIMEOUT );

		if( bTimedOut || bAllAnswered || bQuiet )
		{
			m_bAddrRefreshing = false;
			m_addrServers.RemoveAll();
			m_addrRequestTime.RemoveAll();
			if( m_addrListResponse )
			{
				IServerListResponse *pResponse = m_addrListResponse;
				m_addrListResponse = NULL;
				pResponse->RefreshComplete( bAllAnswered ? NServerResponse::nServerResponded : NServerResponse::nServerFailedToRespond );
			}
			return;
		}

		if( m_flAddrRetryTime < flTime - RETRY_INFO_REQUEST_TIME )
		{
			m_flAddrRetryTime = flTime;
			FOR_EACH_MAP_FAST( m_addrServers, i )
			{
				if( m_addrServers.Element(i) )
					continue;
				RequestServerInfoByAddress( m_addrServers.Key(i) );
			}
		}
	}

	// Single-server ping: timed out if the reply hasn't come back in the window
	if( m_pingResponse && m_flPingStartTime < flTime - INFO_REQUEST_TIMEOUT )
	{
		m_pingResponse = NULL;
	}

	// Single-server player list: same politeness for the game info dialog
	if( m_playerResponse && m_flPlayerStartTime < flTime - INFO_REQUEST_TIMEOUT )
	{
		IServerPlayersResponse *pResponse = m_playerResponse;
		m_playerResponse = NULL;
		pResponse->PlayersFailedToRespond();
	}

	if( !m_bRefreshing )
		return;

	if( m_serverListResponse &&
		m_flStartRequestTime < flTime - INFO_REQUEST_TIMEOUT )
	{
		IServerListResponse *pResponse = m_serverListResponse;
		StopRefresh();
		pResponse->RefreshComplete( NServerResponse::nServerFailedToRespond );
		return;
	}

	if( m_iServersResponded > 0 &&
			m_iServersResponded >= m_serverAddresses.Count() &&
			m_flMasterRequestTime < flTime - MASTER_RESPONSE_TIMEOUT )
	{
		IServerListResponse *pResponse = m_serverListResponse;
		StopRefresh();
		if( pResponse )
			pResponse->RefreshComplete( NServerResponse::nServerResponded );
		return;
	}

	if( m_flRetryRequestTime < flTime - RETRY_INFO_REQUEST_TIME )
	{
		m_flRetryRequestTime = flTime;

		if( m_serverAddresses.Count() == 0 ) // Retry masterserver request
		{
			g_pServersInfo->RequestInternetServerList(m_szGameDir, NULL);
			return;
		}

		if( m_iServersResponded < m_serverAddresses.Count() )
			RetryServersInfoRequest();
	}
}

void CMaster::StopRefresh()
{
	// Stop whatever list this server-info socket was serving: the internet
	// query, a LAN sweep, or an address session.  All three share
	// m_serverListResponse for their callbacks, so only one may be active.
	bool bAnything = m_bRefreshing || m_bLANRefreshing || m_bAddrRefreshing;
	if( !bAnything )
		return;

	m_iServersResponded = 0;
	m_bRefreshing = false;
	m_serverAddresses.RemoveAll();
	m_serversRequestTime.RemoveAll();

	m_bLANRefreshing = false;
	m_flLANLastResponseTime = 0.0;
	m_lanResponded.RemoveAll();

	m_bAddrRefreshing = false;
	m_iAddrServersResponded = 0;
	m_addrServers.RemoveAll();
	m_addrRequestTime.RemoveAll();
	m_a2sRequestTime.RemoveAll();
	m_a2sChallenged.RemoveAll();

	m_serverListResponse = NULL;
}

void CMaster::ReplyInfo( const netadr_t &adr, uint sequence )
{
	static char gamedir[MAX_OSPATH];
	Q_FileBase( com_gamedir, gamedir, sizeof( gamedir ) );

	CUtlBuffer buf;
	buf.EnsureCapacity( 2048 );

	buf.PutUnsignedInt( LittleDWord( CONNECTIONLESS_HEADER ) );
	buf.PutUnsignedChar( S2C_INFOREPLY );

	buf.PutUnsignedInt(sequence);
	buf.PutUnsignedChar( PROTOCOL_VERSION ); // Hardcoded protocol version number
	buf.PutString( sv.GetName() );
	buf.PutString( sv.GetMapName() );
	buf.PutString( gamedir );
	buf.PutString( serverGameDLL->GetGameDescription() );

	// player info
	buf.PutUnsignedChar( sv.GetNumClients() );
	buf.PutUnsignedChar( sv.GetMaxClients() );
	buf.PutUnsignedChar( sv.GetNumFakeClients() );

	// Password?
	buf.PutUnsignedChar( sv.GetPassword() != NULL ? 1 : 0 );

	// Write a byte with some flags that describe what is to follow.
	const char *pchTags = sv_tags.GetString();
	int nFlags = 0;

	if ( pchTags && pchTags[0] != '\0' )
		nFlags |= S2A_EXTRA_DATA_HAS_GAMETAG_DATA;

	buf.PutUnsignedInt( nFlags );

	if ( nFlags & S2A_EXTRA_DATA_HAS_GAMETAG_DATA )
		buf.PutString( pchTags );

	NET_SendPacket( NULL, NS_SERVER, adr, (unsigned char *)buf.Base(), buf.TellPut() );
}

void CMaster::ReplySourceInfo( const netadr_t &adr )
{
	if ( !sv.IsActive() )
		return;

	static char gamedir[MAX_OSPATH];
	Q_FileBase( com_gamedir, gamedir, sizeof( gamedir ) );

	CUtlBuffer buf;
	buf.EnsureCapacity( 2048 );

	buf.PutUnsignedInt( LittleDWord( CONNECTIONLESS_HEADER ) );
	buf.PutUnsignedChar( S2A_INFO_SRC );
	buf.PutUnsignedChar( PROTOCOL_VERSION );
	buf.PutString( sv.GetName() );
	buf.PutString( sv.GetMapName() );
	buf.PutString( gamedir );
	buf.PutString( serverGameDLL ? serverGameDLL->GetGameDescription() : gamedir );
	buf.PutShort( 4000 ); // Garry's Mod AppID
	buf.PutUnsignedChar( sv.GetNumClients() );
	buf.PutUnsignedChar( sv.GetMaxClients() );
	buf.PutUnsignedChar( sv.GetNumFakeClients() );
	buf.PutUnsignedChar( sv.IsDedicated() ? 'd' : 'l' );
#if defined( _WIN32 )
	buf.PutUnsignedChar( 'w' );
#elif defined( OSX )
	buf.PutUnsignedChar( 'm' );
#else
	buf.PutUnsignedChar( 'l' );
#endif
	buf.PutUnsignedChar( sv.GetPassword() != NULL ? 1 : 0 );
	buf.PutUnsignedChar( 0 ); // VAC insecure by default
	buf.PutString( "2020.01.01" );

	const char *pchTags = sv_tags.GetString();
	if ( pchTags && pchTags[0] != '\0' )
	{
		buf.PutUnsignedChar( SOURCE_A2S_EDF_KEYWORDS );
		buf.PutString( pchTags );
	}

	NET_SendPacket( NULL, NS_SERVER, adr, (unsigned char *)buf.Base(), buf.TellPut() );
}

void CMaster::SendA2SInfoQuery( const netadr_t &adr, bool bHasChallenge, int32 nChallenge )
{
	ALIGN4 char string[256] ALIGN4_POST;
	bf_write msg( string, sizeof( string ) );

	msg.WriteLong( CONNECTIONLESS_HEADER );
	msg.WriteByte( A2S_INFO );
	msg.WriteString( A2S_KEY_STRING );
	if ( bHasChallenge )
	{
		msg.WriteLong( nChallenge );
	}

	NET_SendPacket( NULL, NS_CLIENT, adr, msg.GetData(), msg.GetNumBytesWritten() );
}

bool CMaster::MatchesGameFilter( const newgameserver_t &server ) const
{
	if ( m_szGameDir[0] == '\0' )
		return true;
	if ( server.m_szGameDir[0] != '\0' && Q_stricmp( server.m_szGameDir, m_szGameDir ) == 0 )
		return true;
	if ( Q_stricmp( m_szGameDir, "garrysmod" ) == 0 && server.m_nAppID == 4000 )
		return true;
	return false;
}

newgameserver_t *CMaster::ProcessSourceInfo( bf_read &buf, uint16 *pOutGamePort )
{
	static newgameserver_t s;
	memset( &s, 0, sizeof( s ) );
	if ( pOutGamePort )
		*pOutGamePort = 0;

	if ( buf.GetNumBytesLeft() < 1 )
		return NULL;

	s.m_nProtocolVersion = buf.ReadByte();
	buf.ReadString( s.m_szServerName, sizeof( s.m_szServerName ) );
	buf.ReadString( s.m_szMap, sizeof( s.m_szMap ) );
	buf.ReadString( s.m_szGameDir, sizeof( s.m_szGameDir ) );
	buf.ReadString( s.m_szGameDescription, sizeof( s.m_szGameDescription ) );
	if ( buf.IsOverflowed() || buf.GetNumBytesLeft() < 9 )
		return NULL;

	s.m_nAppID = (uint16)buf.ReadWord();
	s.m_nPlayers = buf.ReadByte();
	s.m_nMaxPlayers = buf.ReadByte();
	s.m_nBotPlayers = buf.ReadByte();
	s.m_cServerType = (char)buf.ReadByte();
	s.m_cEnvironment = (char)buf.ReadByte();
	s.m_bPassword = ( buf.ReadByte() != 0 );
	s.m_bSecure = ( buf.ReadByte() != 0 );
	buf.ReadString( s.m_szVersion, sizeof( s.m_szVersion ) );
	if ( buf.IsOverflowed() )
		return NULL;

	s.m_nServerVersion = ParseSourceServerVersion( s.m_szVersion );

	// Optional Source Extra Data Flag (EDF) trailer
	if ( buf.GetNumBytesLeft() >= 1 )
	{
		int nEDF = buf.ReadByte();
		if ( ( nEDF & SOURCE_A2S_EDF_PORT ) && buf.GetNumBytesLeft() >= 2 )
		{
			uint16 nGamePort = (uint16)buf.ReadWord();
			if ( pOutGamePort )
				*pOutGamePort = nGamePort;
		}
		if ( ( nEDF & SOURCE_A2S_EDF_STEAMID ) && buf.GetNumBytesLeft() >= 8 )
		{
			s.m_ulSteamID = (uint64)buf.ReadLongLong();
		}
		if ( ( nEDF & SOURCE_A2S_EDF_SOURCETV ) && buf.GetNumBytesLeft() >= 2 )
		{
			buf.ReadWord(); // SourceTV port
			char szSTVName[256];
			buf.ReadString( szSTVName, sizeof( szSTVName ) );
		}
		if ( ( nEDF & SOURCE_A2S_EDF_KEYWORDS ) && buf.GetNumBytesLeft() >= 1 )
		{
			buf.ReadString( s.m_szGameTags, sizeof( s.m_szGameTags ) );
			if ( s.m_szGameTags[0] != '\0' )
				s.m_iFlags |= S2A_EXTRA_DATA_HAS_GAMETAG_DATA;
		}
		if ( ( nEDF & SOURCE_A2S_EDF_GAMEID ) && buf.GetNumBytesLeft() >= 8 )
		{
			uint64 ulGameID = (uint64)buf.ReadLongLong();
			if ( s.m_nAppID == 0 )
				s.m_nAppID = (uint16)( ulGameID & 0xFFFFFFULL );
		}
		if ( buf.IsOverflowed() )
			return NULL;
	}

	return &s;
}

newgameserver_t &CMaster::ProcessInfo(bf_read &buf)
{
	static newgameserver_t s;
	memset( &s, 0, sizeof(s) );

	s.m_nProtocolVersion = buf.ReadByte();

	buf.ReadString( s.m_szServerName, sizeof(s.m_szServerName) );
	buf.ReadString( s.m_szMap, sizeof(s.m_szMap) );
	buf.ReadString( s.m_szGameDir, sizeof(s.m_szGameDir) );

	buf.ReadString( s.m_szGameDescription, sizeof(s.m_szGameDescription) );

	// player info
	s.m_nPlayers = buf.ReadByte();
	s.m_nMaxPlayers = buf.ReadByte();
	s.m_nBotPlayers = buf.ReadByte();

	// Password?
	s.m_bPassword = buf.ReadByte();
	s.m_iFlags = buf.ReadLong();

	if( s.m_iFlags & S2A_EXTRA_DATA_HAS_GAMETAG_DATA )
	{
		buf.ReadString( s.m_szGameTags, sizeof(s.m_szGameTags) );
	}

	return s;
}

void CMaster::ProcessConnectionlessPacket( netpacket_t *packet )
{
	static ALIGN4 char string[2048] ALIGN4_POST;    // Buffer for sending heartbeat

	uint ip; uint16 port;

	bf_read msg = packet->message;
	char c = msg.ReadChar();

	if ( c == 0  )
		return;

	switch( c )
	{
		case M2S_CHALLENGE:
		{
			RespondToHeartbeatChallenge( packet->from, msg );
			break;
		}
		case M2C_QUERY:
		{
			if( !m_bRefreshing )
				break;

			ip = msg.ReadLong();
			port = msg.ReadShort();

			while( ip != 0 && port != 0 )
			{
				netadr_t adr(ip, port);

				unsigned short index = m_serverAddresses.Find(adr);
				if( index != m_serverAddresses.InvalidIndex() )
				{
					ip = msg.ReadLong();
					port = msg.ReadShort();
					continue;
				}

				m_serverAddresses.Insert(adr, false);
				RequestServerInfo(adr);

				ip = msg.ReadLong();
				port = msg.ReadShort();
			}
			break;
		}
		case C2S_INFOREQUEST:
		{
			ReplyInfo(packet->from, msg.ReadLong());
			break;
		}
		case A2S_INFO:
		{
			if ( !sv.IsActive() )
				break;
			char szQuery[64];
			if ( msg.ReadString( szQuery, sizeof( szQuery ) ) && Q_strcmp( szQuery, A2S_KEY_STRING ) == 0 )
			{
				ReplySourceInfo( packet->from );
			}
			break;
		}
		case S2C_CHALLENGE:
		{
			// Only intercept A2S anti-DDoS challenge replies (exact 4-byte payload)
			// while a serverlist/ping/player query is active so normal game-connect
			// S2C_CHALLENGE packets (which start with S2C_MAGICVERSION) are untouched.
			const bool bExpectingA2SChallenge =
				m_bLANRefreshing || m_bAddrRefreshing || m_bRefreshing ||
				( m_pingResponse != NULL ) || ( m_playerResponse != NULL );
			if ( !bExpectingA2SChallenge || msg.GetNumBytesLeft() != 4 )
				break;

			int32 nChallenge = msg.ReadLong();
			if ( m_a2sChallenged.Find( packet->from ) != m_a2sChallenged.InvalidIndex() )
				break;

			m_a2sChallenged.Insert( packet->from, true );

			if ( m_playerResponse && packet->from.CompareAdr( m_playerAdr ) )
			{
				ALIGN4 char reqBuf[64] ALIGN4_POST;
				bf_write req( reqBuf, sizeof( reqBuf ) );
				req.WriteLong( CONNECTIONLESS_HEADER );
				req.WriteByte( A2S_PLAYER );
				req.WriteLong( nChallenge );
				NET_SendPacket( NULL, NS_CLIENT, packet->from, req.GetData(), req.GetNumBytesWritten() );
				break;
			}

			double flNow = Plat_FloatTime();
			unsigned short reqIdx = m_a2sRequestTime.Find( packet->from );
			if ( reqIdx != m_a2sRequestTime.InvalidIndex() )
				m_a2sRequestTime[reqIdx] = flNow;
			else
				m_a2sRequestTime.Insert( packet->from, flNow );

			if ( m_bLANRefreshing )
				m_flLANLastResponseTime = flNow;

			SendA2SInfoQuery( packet->from, true, nChallenge );
			break;
		}
		case S2A_INFO_SRC:
		{
			if ( !m_pingResponse && !m_bAddrRefreshing && !m_bRefreshing && !m_bLANRefreshing )
				break;

			uint16 nGamePort = 0;
			newgameserver_t *pServer = ProcessSourceInfo( msg, &nGamePort );
			if ( !pServer )
				break;

			double flNow = Plat_FloatTime();
			double flSentTime = flNow;
			unsigned short reqIdx = m_a2sRequestTime.Find( packet->from );
			if ( reqIdx != m_a2sRequestTime.InvalidIndex() )
				flSentTime = m_a2sRequestTime[reqIdx];
			else if ( m_bLANRefreshing && m_flStartRequestTime > 0.0 )
				flSentTime = m_flStartRequestTime;

			int nPingMs = (int)( ( flNow - flSentTime ) * 1000.0 );
			if ( nPingMs < 0 )
				nPingMs = 0;

			pServer->m_nQueryPort = packet->from.GetPort();
			pServer->m_NetAdr = packet->from;
			if ( nGamePort != 0 )
				pServer->m_NetAdr.SetPort( nGamePort );
			pServer->m_nPing = nPingMs;
			pServer->m_bHadSuccessfulResponse = true;

			// Single-server ping (game info dialog)
			if ( m_pingResponse && packet->from.CompareAdr( m_pingAdr ) )
			{
				IServerPingResponse *pResponse = m_pingResponse;
				m_pingResponse = NULL;
				pServer->m_nPing = (int)( ( flNow - m_flPingStartTime ) * 1000.0 );
				if ( pServer->m_nPing < 0 )
					pServer->m_nPing = 0;
				pResponse->ServerResponded( *pServer );
				break;
			}

			// Address-list session (favorites/history/direct connect)
			if ( m_bAddrRefreshing )
			{
				unsigned short addrIndex = m_addrServers.Find( packet->from );
				if ( addrIndex != m_addrServers.InvalidIndex() )
				{
					if ( !m_addrServers[addrIndex] )
					{
						m_addrServers[addrIndex] = true;
						m_iAddrServersResponded++;
						m_flAddrLastResponseTime = flNow;
						if ( m_addrListResponse )
							m_addrListResponse->ServerResponded( *pServer );
					}
					break;
				}
			}

			// Internet refresh
			if ( m_bRefreshing )
			{
				unsigned short index = m_serverAddresses.Find( packet->from );
				if ( index != m_serverAddresses.InvalidIndex() && !m_serverAddresses[index] )
				{
					if ( !MatchesGameFilter( *pServer ) )
						break;
					m_serverAddresses[index] = true;
					m_iServersResponded++;
					if ( m_serverListResponse )
						m_serverListResponse->ServerResponded( *pServer );
					break;
				}
			}

			// LAN sweep: accept any matching Source server reply, deduplicated by resolved address
			if ( m_bLANRefreshing )
			{
				if ( !MatchesGameFilter( *pServer ) )
					break;
				if ( m_lanResponded.Find( pServer->m_NetAdr ) == m_lanResponded.InvalidIndex() )
				{
					m_lanResponded.Insert( pServer->m_NetAdr, true );
					m_flLANLastResponseTime = flNow;
					if ( m_serverListResponse )
						m_serverListResponse->ServerResponded( *pServer );
				}
			}
			break;
		}
		case S2C_INFOREPLY:
		{
			// The stream now starts at the sequence number (caller stripped the
			// connectionless header, ReadChar above consumed the reply opcode).
			uint sequence = msg.ReadLong();

			// Single-server ping (game info dialog)
			if( m_pingResponse && packet->from.CompareAdr( m_pingAdr ) && sequence == m_iPingSequence )
			{
				IServerPingResponse *pResponse = m_pingResponse;
				m_pingResponse = NULL;

				newgameserver_t &pingServer = ProcessInfo( msg );
				pingServer.m_nPing = (Plat_FloatTime()-m_flPingStartTime)*1000.0;
				pingServer.m_NetAdr = packet->from;
				pingServer.m_bHadSuccessfulResponse = true;
				pResponse->ServerResponded( pingServer );
				break;
			}

			// Address-list session (favorites/history/direct connect)
			if( m_bAddrRefreshing )
			{
				unsigned short addrIndex = m_addrServers.Find(packet->from);
				unsigned short addrRequest = m_addrRequestTime.Find(sequence);
				if( addrIndex != m_addrServers.InvalidIndex() && addrRequest != m_addrRequestTime.InvalidIndex() )
				{
					double addrTime = m_addrRequestTime[addrRequest];
					newgameserver_t &addrServer = ProcessInfo( msg );
					addrServer.m_nPing = (Plat_FloatTime()-addrTime)*1000.0;
					addrServer.m_NetAdr = packet->from;
					addrServer.m_bHadSuccessfulResponse = true;

					if( !m_addrServers[addrIndex] )
					{
						m_addrServers[addrIndex] = true;
						m_iAddrServersResponded++;
						m_flAddrLastResponseTime = Plat_FloatTime();
						if( m_addrListResponse )
							m_addrListResponse->ServerResponded( addrServer );
					}
					break;
				}
			}

			// Internet refresh: match sender + sequence, as before
			if( m_bRefreshing )
			{
				unsigned short index = m_serverAddresses.Find(packet->from);
				unsigned short rindex = m_serversRequestTime.Find(sequence);

				if( index != m_serverAddresses.InvalidIndex() &&
					rindex != m_serversRequestTime.InvalidIndex() &&
					!m_serverAddresses[index] ) // shit happens
				{
					double requestTime = m_serversRequestTime[rindex];

					m_serverAddresses[index] = true;
					newgameserver_t &s = ProcessInfo( msg );
					s.m_nPing = (Plat_FloatTime()-requestTime)*1000.0;
					s.m_NetAdr = packet->from;
					s.m_bHadSuccessfulResponse = true;
					if( m_serverListResponse )
						m_serverListResponse->ServerResponded( s );

					m_iServersResponded++;
					break;
				}
			}

			// LAN sweep: addresses are unknown in advance (broadcast query), so
			// any unmatched reply that arrives while listening counts
			if( m_bLANRefreshing )
			{
				newgameserver_t &lanServer = ProcessInfo( msg );
				lanServer.m_NetAdr = packet->from;
				lanServer.m_bHadSuccessfulResponse = true;
				lanServer.m_nPing = (int)( ( Plat_FloatTime() - m_flStartRequestTime ) * 1000.0 );
				if ( lanServer.m_nPing < 0 )
					lanServer.m_nPing = 0;
				if ( m_lanResponded.Find( lanServer.m_NetAdr ) == m_lanResponded.InvalidIndex() )
				{
					m_lanResponded.Insert( lanServer.m_NetAdr, true );
					m_flLANLastResponseTime = Plat_FloatTime();
					if( m_serverListResponse )
						m_serverListResponse->ServerResponded( lanServer );
				}
			}
			break;
		}
		case S2C_PLAYERREPLY:
		{
			if( !m_playerResponse || !packet->from.CompareAdr( m_playerAdr ) )
				break;

			uint playerSeq = msg.ReadLong();
			if( playerSeq != m_iPlayerSequence )
				break;

			int nPlayers = msg.ReadByte();
			for( int i = 0; i < nPlayers; i++ )
			{
				msg.ReadByte(); // slot index
				char szPlayerName[64];
				msg.ReadString( szPlayerName, sizeof( szPlayerName ) );
				int score = msg.ReadLong();
				float duration = msg.ReadFloat();
				m_playerResponse->AddPlayerToList( szPlayerName, score, duration );
			}

			IServerPlayersResponse *pResponse = m_playerResponse;
			m_playerResponse = NULL;
			pResponse->PlayersRefreshComplete();
			break;
		}
		case S2A_PLAYER:
		{
			if ( !m_playerResponse || !packet->from.CompareAdr( m_playerAdr ) )
				break;

			if ( msg.GetNumBytesLeft() < 1 )
				break;

			int nPlayers = msg.ReadByte();
			for ( int i = 0; i < nPlayers && !msg.IsOverflowed() && msg.GetNumBytesLeft() >= 1; ++i )
			{
				msg.ReadByte(); // player index
				char szPlayerName[128];
				msg.ReadString( szPlayerName, sizeof( szPlayerName ) );
				if ( msg.IsOverflowed() || msg.GetNumBytesLeft() < 8 )
					break;
				int score = msg.ReadLong();
				float duration = msg.ReadFloat();
				m_playerResponse->AddPlayerToList( szPlayerName, score, duration );
			}

			IServerPlayersResponse *pResponse = m_playerResponse;
			m_playerResponse = NULL;
			pResponse->PlayersRefreshComplete();
			break;
		}
	}
}

void CMaster::RequestServerInfo( const netadr_t &adr )
{
	static ALIGN4 char string[256] ALIGN4_POST;    // Buffer for sending heartbeat
	bf_write msg( string, sizeof(string) );

	msg.WriteLong( CONNECTIONLESS_HEADER );
	msg.WriteByte( C2S_INFOREQUEST );
	msg.WriteLong( m_iInfoSequence );
	m_serversRequestTime.Insert(m_iInfoSequence, Plat_FloatTime());

	m_iInfoSequence++;
	NET_SendPacket( NULL, NS_CLIENT, adr, msg.GetData(), msg.GetNumBytesWritten() );
}

void CMaster::RequestServerInfoByAddress( const netadr_t &adr )
{
	double flNow = Plat_FloatTime();

	static ALIGN4 char string[256] ALIGN4_POST;
	bf_write msg( string, sizeof(string) );

	msg.WriteLong( CONNECTIONLESS_HEADER );
	msg.WriteByte( C2S_INFOREQUEST );
	msg.WriteLong( m_iInfoSequence );
	m_addrRequestTime.Insert( m_iInfoSequence, flNow );

	m_iInfoSequence++;
	NET_SendPacket( NULL, NS_CLIENT, adr, msg.GetData(), msg.GetNumBytesWritten() );

	// Also query using standard Valve Source A2S_INFO so vanilla GMod servers reply
	unsigned short reqIdx = m_a2sRequestTime.Find( adr );
	if ( reqIdx != m_a2sRequestTime.InvalidIndex() )
		m_a2sRequestTime[reqIdx] = flNow;
	else
		m_a2sRequestTime.Insert( adr, flNow );
	SendA2SInfoQuery( adr );
}

void CMaster::RetryServersInfoRequest()
{
	FOR_EACH_MAP_FAST( m_serverAddresses, i )
	{
		bool bResponded = m_serverAddresses.Element(i);
		if( bResponded )
			continue;

		const netadr_t adr = m_serverAddresses.Key(i);
		RequestServerInfo( adr );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Sends a heartbeat to the master server
// Input  : *p - x00\x00\x00\x00\x00\x00
//-----------------------------------------------------------------------------
void CMaster::SendHeartbeat ( adrlist_t *p )
{
	static ALIGN4 char string[256] ALIGN4_POST;    // Buffer for sending heartbeat
	char        szGD[ MAX_OSPATH ];

	if ( !p )
		return;

	// Still waiting on challenge response?
	if ( p->heartbeatwaiting )
		return;

	// Waited too long
	if ( (realtime - p->heartbeatwaitingtime ) >= HB_TIMEOUT )
		return;

	// Send to master
		Q_FileBase( com_gamedir, szGD, sizeof( szGD ) );

	bf_write buf( string, sizeof(string) );
	buf.WriteLong( CONNECTIONLESS_HEADER );
	buf.WriteByte( S2M_HEARTBEAT );
	buf.WriteLong( p->heartbeatchallenge );
	buf.WriteShort( PROTOCOL_VERSION );
	buf.WriteString( szGD );

	NET_SendPacket( NULL, NS_SERVER, p->adr, buf.GetData(), buf.GetNumBytesWritten() );
}

//-----------------------------------------------------------------------------
// Purpose: Requests a challenge so we can then send a heartbeat
//-----------------------------------------------------------------------------
void CMaster::CheckHeartbeat (void)
{
	adrlist_t *p;
	ALIGN4 char buf[256] ALIGN4_POST;

	if ( m_bNoMasters ||      // We are ignoring heartbeats
		IsLan() ||           // Lan servers don't heartbeat
		(sv.GetMaxClients() <= 1) ||  // not a multiplayer server.
		!sv.IsActive() )			  // only heartbeat if a server is running.
		return;

	p = m_pMasterAddresses;
	while ( p )
	{
		// Time for another try?
		if ( ( realtime - p->last_heartbeat) < HEARTBEAT_SECONDS)  // not time to send yet
		{
			p = p->next;
			continue;
		}

		// Should we resend challenge request?
		if ( p->heartbeatwaiting &&
			( ( realtime - p->heartbeatwaitingtime ) < HB_TIMEOUT ) )
		{
			p = p->next;
			continue;
		}

		int32 challenge = RandomInt( 0, INT_MAX );

		p->heartbeatwaiting     = true;
		p->heartbeatwaitingtime = realtime;

		p->last_heartbeat       = realtime;  // Flag at start so we don't just keep trying for hb's when
		p->heartbeatchallenge = challenge;

		bf_write msg("Master Join", buf, sizeof(buf));

		msg.WriteLong( CONNECTIONLESS_HEADER );
		msg.WriteByte( S2M_GETCHALLENGE );
		msg.WriteLong( challenge );

		// Send to master asking for a challenge #
		NET_SendPacket( NULL, NS_SERVER, p->adr, msg.GetData(), msg.GetNumBytesWritten() );
	}
}

//-----------------------------------------------------------------------------
// Purpose: Server is shutting down, unload master servers list, tell masters that we are closing the server
//-----------------------------------------------------------------------------
void CMaster::ShutdownConnection( void )
{
	adrlist_t *p;

	if ( !host_initialized )
		return;

	if ( m_bNoMasters ||      // We are ignoring heartbeats
		IsLan() ||           // Lan servers don't heartbeat
		(sv.GetMaxClients() <= 1) )   // not a multiplayer server.
		return;

	// header + opcode: a bare opcode byte never survives the receive
	// dispatcher on the master side
	unsigned char packet[5] = { 0xFF, 0xFF, 0xFF, 0xFF, S2M_SHUTDOWN };

	p = m_pMasterAddresses;
	while ( p )
	{
		NET_SendPacket( NULL, NS_SERVER, p->adr, packet, sizeof(packet) );
		p->last_heartbeat = -99999.0;
		p = p->next;
	}
}

//-----------------------------------------------------------------------------
// Purpose: Add server to the master list
// Input  : *adr - 
//-----------------------------------------------------------------------------
void CMaster::AddServer( netadr_t *adr )
{
	adrlist_t *n;

	// See if it's there
	n = m_pMasterAddresses;
	while ( n )
	{
		if ( n->adr.CompareAdr( *adr ) )
			break;
		n = n->next;
	}

	// Found it in the list.
	if ( n )
		return;

	n = ( adrlist_t * ) malloc ( sizeof( adrlist_t ) );
	if ( !n )
		Sys_Error( "Error allocating %zd bytes for master address.", sizeof( adrlist_t ) );

	memset( n, 0, sizeof( adrlist_t ) );

	n->adr = *adr;

	// Queue up a full heartbeat to all master servers.
	n->last_heartbeat = -99999.0;

	// Link it in.
	n->next = m_pMasterAddresses;
	m_pMasterAddresses = n;
}

//-----------------------------------------------------------------------------
// Purpose: replaces the built-in master addresses with cfg/masterservers.txt
//			(one ip:port per line, '#' comments).  The stock addresses belong
//			to a third-party master that no longer answers, so a self-hosted
//			master is the way to populate the internet list.
//-----------------------------------------------------------------------------
void CMaster::LoadCustomMasterList()
{
	FileHandle_t hFile = g_pFileSystem->Open( "cfg/masterservers.txt", "r", "GAME" );
	if ( hFile == FILESYSTEM_INVALID_HANDLE )
		return;

	// drop the built-in defaults: a custom list means the operator wants
	// exactly their own masters
	adrlist_t *p = m_pMasterAddresses;
	while ( p )
	{
		adrlist_t *n = p->next;
		free( p );
		p = n;
	}
	m_pMasterAddresses = NULL;

	char szLine[256];
	while ( g_pFileSystem->ReadLine( szLine, sizeof(szLine), hFile ) )
	{
		char *psz = szLine;
		while ( *psz == ' ' || *psz == '\t' )
			psz++;
		if ( *psz == '#' || *psz == '\n' || *psz == '\r' || *psz == 0 )
			continue;

		char *pszEnd = psz;
		while ( *pszEnd && *pszEnd != '\n' && *pszEnd != '\r' && *pszEnd != '#' )
			pszEnd++;
		*pszEnd = 0;
		while ( pszEnd > psz && ( pszEnd[-1] == ' ' || pszEnd[-1] == '\t' ) )
			*--pszEnd = 0;

		netadr_t adr;
		if ( NET_StringToAdr( psz, &adr ) && adr.GetPort() )
		{
			adr.SetType( NA_IP );
			if ( adr.IsLocalhost() )
			{
				// NET_SendPacket loops packets addressed to 127.0.0.1 back
				// inside the process; a master there is unreachable
				Msg( "Master server %s is loopback - queries never leave the process, use a real adapter ip!", adr.ToString() );
			}
			AddServer( &adr );
			Msg( "Master server: %s\n", adr.ToString() );
		}
	}

	g_pFileSystem->Close( hFile );
}

//-----------------------------------------------------------------------------
// Purpose: Add built-in default master if woncomm.lst doesn't parse
//-----------------------------------------------------------------------------
void CMaster::UseDefault ( void )
{
	netadr_t adr;

	for( int i = 0; i < ARRAYSIZE(g_MasterServers);i++ )
	{
		// Convert to netadr_t
		if ( NET_StringToAdr ( g_MasterServers[i], &adr ) )
		{
			// Add to master list
			AddServer( &adr );
		}
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CMaster::RespondToHeartbeatChallenge( netadr_t &from, bf_read &msg )
{
	adrlist_t *p;
	uint challenge, challenge2;

	// No masters, just ignore.
	if ( !m_pMasterAddresses )
		return;

	p = m_pMasterAddresses;
	while ( p )
	{
		if ( from.CompareAdr( p->adr ) )
			break;

		p = p->next;
	}

	// Not a known master server.
	if ( !p )
		return;

	challenge = msg.ReadLong();
	challenge2 = msg.ReadLong();

	if( p->heartbeatchallenge != challenge2 )
	{
		Warning("unexpected master server info query packet (wrong challenge!)\n");
		return;
	}

	// Kill timer
	p->heartbeatwaiting   = false;
	p->heartbeatchallenge = challenge;

	// Send the actual heartbeat request to this master server.
	SendHeartbeat( p );
}

//-----------------------------------------------------------------------------
// Purpose: Add/remove master servers
//-----------------------------------------------------------------------------
void CMaster::AddMaster_f ( const CCommand &args )
{
	CUtlString cmd( ( args.ArgC() > 1 ) ? args[ 1 ] : "" );

	netadr_t adr;

	if( !NET_StringToAdr(cmd.String(), &adr) )
	{
		Warning("Invalid address\n");
		return;
	}

	this->AddServer(&adr);
}


//-----------------------------------------------------------------------------
// Purpose: Send a new heartbeat to the master
//-----------------------------------------------------------------------------
void CMaster::Heartbeat_f (void)
{
	adrlist_t *p;

	p = m_pMasterAddresses;
	while ( p )
	{
		// Queue up a full hearbeat
		p->last_heartbeat = -9999.0;
		p->heartbeatwaitingtime = -9999.0;
		p = p->next;
	}
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void AddMaster_f( const CCommand &args )
{
	master->AddMaster_f( args );
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void Heartbeat1_f( void )
{
	master->Heartbeat_f();
}

static ConCommand setmaster("addmaster", AddMaster_f );
static ConCommand heartbeat("heartbeat", Heartbeat1_f, "Force heartbeat of master servers" ); 

//-----------------------------------------------------------------------------
// Purpose: Adds master server console commands
//-----------------------------------------------------------------------------
void CMaster::Init( void )
{
	// Already able to initialize at least once?
	if ( m_bInitialized )
		return;

	// So we don't do this a send time.sv_mas
	m_bInitialized = true;

	UseDefault();
}

//-----------------------------------------------------------------------------
// Purpose: 
//-----------------------------------------------------------------------------
void CMaster::Shutdown(void)
{
	adrlist_t *p, *n;

	// Free the master list now.
	p = m_pMasterAddresses;
	while ( p )
	{
		n = p->next;
		free( p );
		p = n;
	}

	m_pMasterAddresses = NULL;
}

// ServersInfo
void CMaster::RequestInternetServerList(const char *gamedir, IServerListResponse *response)
{

	// At the main menu the engine runs in loopback-only mode: no UDP sockets
	// exist and outgoing queries would be dropped silently inside
	// NET_SendPacket.  Bring the network up the same way hosting/connecting
	// does before we send anything.
	if ( !NET_IsMultiplayer() )
		NET_SetMutiplayer( true );
	if( m_bNoMasters ) return;
	strncpy( m_szGameDir, gamedir, sizeof(m_szGameDir) );

	if( response && !m_bLoadedCustomMasterList )
	{
		m_bLoadedCustomMasterList = true;
		LoadCustomMasterList();
	}

		if( response )
		{
			StopRefresh();
			m_bRefreshing = true;
			m_serverListResponse = response;
			m_flRetryRequestTime = m_flStartRequestTime = m_flMasterRequestTime = Plat_FloatTime();
		}

	ALIGN4 char buf[256] ALIGN4_POST;
	bf_write msg(buf, sizeof(buf));

	// the receive side dispatches connectionless packets by the 0xffffffff
	// header only, so every packet we point at a master must carry it
	msg.WriteLong( CONNECTIONLESS_HEADER );
	msg.WriteByte( C2M_CLIENTQUERY );
	msg.WriteString(gamedir);

	adrlist_t *p;

	p = m_pMasterAddresses;
	while ( p )
	{
		NET_SendPacket(NULL, NS_CLIENT, p->adr, msg.GetData(), msg.GetNumBytesWritten() );
		p = p->next;
	}
}

void CMaster::RequestLANServerList(const char *gamedir, IServerListResponse *response)
{

	// At the main menu the engine runs in loopback-only mode: no UDP sockets
	// exist and outgoing queries would be dropped silently inside
	// NET_SendPacket.  Bring the network up the same way hosting/connecting
	// does before we send anything.
	if ( !NET_IsMultiplayer() )
		NET_SetMutiplayer( true );
	if( !response )
		return;

	strncpy( m_szGameDir, gamedir, sizeof(m_szGameDir) );

	// A LAN sweep replaces whatever the internet query was doing on this
	// socket: both use m_serverListResponse for their callbacks.
	StopRefresh();
	StopAddressRefresh();

	m_serverListResponse = response;
	m_bLANRefreshing = true;
	m_flLANLastResponseTime = 0.0;
	m_flStartRequestTime = Plat_FloatTime();
	m_lanResponded.RemoveAll();
	m_a2sRequestTime.RemoveAll();
	m_a2sChallenged.RemoveAll();

	// Broadcast both legacy C2S_INFOREQUEST ('v') and standard Valve Source
	// A2S_INFO ('T') to limited broadcast (255.255.255.255) and each active
	// non-loopback IPv4 subnet's directed broadcast address (e.g. 192.168.5.255).
	for ( int i = 0; i < ARRAYSIZE( s_LANQueryPorts ); i++ )
	{
		CUtlVector<netadr_t> bcastAdrs;
		CollectLANBroadcastAddresses( bcastAdrs, s_LANQueryPorts[i] );

		for ( int j = 0; j < bcastAdrs.Count(); ++j )
		{
			const netadr_t &adr = bcastAdrs[j];

			ALIGN4 char buf[256] ALIGN4_POST;
			bf_write msg( buf, sizeof( buf ) );
			msg.WriteLong( CONNECTIONLESS_HEADER );
			msg.WriteByte( C2S_INFOREQUEST );
			msg.WriteLong( m_iInfoSequence );
			m_iInfoSequence++;
			NET_SendPacket( NULL, NS_CLIENT, adr, msg.GetData(), msg.GetNumBytesWritten() );

			SendA2SInfoQuery( adr );
		}
	}
}

void CMaster::RequestServerListByAddress( const netadr_t *pAdrs, int nCount, IServerListResponse *response )
{

	// At the main menu the engine runs in loopback-only mode: no UDP sockets
	// exist and outgoing queries would be dropped silently inside
	// NET_SendPacket.  Bring the network up the same way hosting/connecting
	// does before we send anything.
	if ( !NET_IsMultiplayer() )
		NET_SetMutiplayer( true );
	if( !response || !pAdrs || nCount <= 0 )
	{
		if( response )
			response->RefreshComplete( NServerResponse::nNoServersListedOnMasterServer );
		return;
	}

	StopRefresh();
	StopAddressRefresh();

	m_addrListResponse = response;
	m_bAddrRefreshing = true;
	m_iAddrServersResponded = 0;
	m_flAddrStartTime = m_flAddrRetryTime = m_flAddrLastResponseTime = Plat_FloatTime();
	m_addrServers.RemoveAll();
	m_addrRequestTime.RemoveAll();
	m_a2sRequestTime.RemoveAll();
	m_a2sChallenged.RemoveAll();

	for( int i = 0; i < nCount; i++ )
	{
		m_addrServers.Insert( pAdrs[i], false );
	}

	FOR_EACH_MAP_FAST( m_addrServers, i )
	{
		RequestServerInfoByAddress( m_addrServers.Key(i) );
	}
}

void CMaster::PingServer( const netadr_t &adr, IServerPingResponse *response )
{

	// At the main menu the engine runs in loopback-only mode: no UDP sockets
	// exist and outgoing queries would be dropped silently inside
	// NET_SendPacket.  Bring the network up the same way hosting/connecting
	// does before we send anything.
	if ( !NET_IsMultiplayer() )
		NET_SetMutiplayer( true );
	if( !response )
		return;

	m_pingResponse = response;
	m_pingAdr = adr;
	m_flPingStartTime = Plat_FloatTime();
	m_iPingSequence = m_iInfoSequence++;

	unsigned short chalIdx = m_a2sChallenged.Find( adr );
	if ( chalIdx != m_a2sChallenged.InvalidIndex() )
		m_a2sChallenged.RemoveAt( chalIdx );
	unsigned short reqIdx = m_a2sRequestTime.Find( adr );
	if ( reqIdx != m_a2sRequestTime.InvalidIndex() )
		m_a2sRequestTime[reqIdx] = m_flPingStartTime;
	else
		m_a2sRequestTime.Insert( adr, m_flPingStartTime );

	static ALIGN4 char string[256] ALIGN4_POST;
	bf_write msg( string, sizeof(string) );

	msg.WriteLong( CONNECTIONLESS_HEADER );
	msg.WriteByte( C2S_INFOREQUEST );
	msg.WriteLong( m_iPingSequence );
	NET_SendPacket( NULL, NS_CLIENT, adr, msg.GetData(), msg.GetNumBytesWritten() );

	SendA2SInfoQuery( adr );
}

void CMaster::RequestPlayerList( const netadr_t &adr, IServerPlayersResponse *response )
{
	// At the main menu the engine runs in loopback-only mode: no UDP sockets
	// exist and outgoing queries would be dropped silently inside
	// NET_SendPacket.  Bring the network up the same way hosting/connecting
	// does before we send anything.
	if ( !NET_IsMultiplayer() )
		NET_SetMutiplayer( true );
	if( !response )
		return;

	m_playerResponse = response;
	m_playerAdr = adr;
	m_flPlayerStartTime = Plat_FloatTime();
	m_iPlayerSequence = m_iInfoSequence++;

	unsigned short chalIdx = m_a2sChallenged.Find( adr );
	if ( chalIdx != m_a2sChallenged.InvalidIndex() )
		m_a2sChallenged.RemoveAt( chalIdx );

	static ALIGN4 char string[256] ALIGN4_POST;
	bf_write msg( string, sizeof(string) );

	msg.WriteLong( CONNECTIONLESS_HEADER );
	msg.WriteByte( C2S_PLAYERREQUEST );
	msg.WriteLong( m_iPlayerSequence );
	NET_SendPacket( NULL, NS_CLIENT, adr, msg.GetData(), msg.GetNumBytesWritten() );

	static ALIGN4 char a2sBuf[64] ALIGN4_POST;
	bf_write a2sMsg( a2sBuf, sizeof(a2sBuf) );

	a2sMsg.WriteLong( CONNECTIONLESS_HEADER );
	a2sMsg.WriteByte( A2S_PLAYER );
	a2sMsg.WriteLong( -1 );
	NET_SendPacket( NULL, NS_CLIENT, adr, a2sMsg.GetData(), a2sMsg.GetNumBytesWritten() );
}

void CMaster::CancelPlayerRequest()
{
	// The game info dialog calls this from its destructor: drop its pending
	// ping and player query so replies can never reach a deleted dialog.
	m_pingResponse = NULL;
	m_playerResponse = NULL;
}

void CMaster::StopAddressRefresh()
{
	if( !m_bAddrRefreshing )
		return;

	m_bAddrRefreshing = false;
	m_addrListResponse = NULL;
	m_iAddrServersResponded = 0;
	m_addrServers.RemoveAll();
	m_addrRequestTime.RemoveAll();
	m_a2sRequestTime.RemoveAll();
	m_a2sChallenged.RemoveAll();
}

void CMaster::AddServerAddresses( netadr_t **adr, int count )
{

}
