#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif
#ifdef __ANDROID__
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>
#endif

#include <curl/curl.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "cbase.h"
#include "luamanager.h"
#include "tier0/icommandline.h"
#include "tier0/memdbgon.h"

namespace
{
constexpr size_t kMaxBody = 8 * 1024 * 1024;
constexpr size_t kMaxHeaders = 32 * 1024;
constexpr size_t kMaxUrl = 4096;
constexpr size_t kMaxRequests = 8;
constexpr int kMaxRedirects = 8;

struct HttpUrl
{
	std::string host, port;
	bool secure;
};

struct HttpRequest
{
	lua_State *state = nullptr;
	int callback = LUA_NOREF;
	std::string url, method, body, response;
	std::vector<std::pair<std::string, std::string>> requestHeaders, responseHeaders;
	size_t responseHeaderBytes = 0;
	const char *error = "unsuccessful";
	long status = 0;
	int timeout = 60;
	bool allowLocal = false;
	std::atomic<bool> done{false}, cancelled{false};
	std::thread worker;
};

bool ReadUrlPart( CURLU *url, CURLUPart part, std::string &value )
{
	char *raw = nullptr;
	if ( curl_url_get( url, part, &raw, CURLU_DEFAULT_PORT ) != CURLUE_OK ) return false;
	std::unique_ptr<char, decltype( &curl_free )> text( raw, curl_free );
	value = text.get();
	return true;
}

bool ParseUrl( const std::string &url, HttpUrl &parsed )
{
	if ( url.empty() || url.size() > kMaxUrl ) return false;
	for ( unsigned char c : url )
		if ( c <= 32 || c == 127 || c == '\\' ) return false;

	std::unique_ptr<CURLU, decltype( &curl_url_cleanup )> handle( curl_url(), curl_url_cleanup );
	std::string scheme;
	if ( !handle || curl_url_set( handle.get(), CURLUPART_URL, url.c_str(), CURLU_DISALLOW_USER ) != CURLUE_OK ||
	     !ReadUrlPart( handle.get(), CURLUPART_SCHEME, scheme ) ||
	     !ReadUrlPart( handle.get(), CURLUPART_HOST, parsed.host ) ||
	     !ReadUrlPart( handle.get(), CURLUPART_PORT, parsed.port ) ) return false;
	parsed.secure = scheme == "https";
	return parsed.secure || scheme == "http";
}

bool IsPublicAddress( const sockaddr *address )
{
	if ( address->sa_family == AF_INET )
	{
		const uint32 ip = ntohl( reinterpret_cast<const sockaddr_in *>( address )->sin_addr.s_addr );
		const unsigned first = ip >> 24;
		const unsigned firstTwo = ip >> 16;
		const unsigned firstThree = ip >> 8;
		return first && first != 10 && first != 127 && first < 224 && firstTwo != 0xa9fe &&
		       firstTwo != 0xc0a8 && ( ip >> 20 ) != 0xac1 && ( ip >> 22 ) != 0x191 &&
		       firstTwo != 0xc612 && firstTwo != 0xc613 && firstThree != 0xc00000 &&
		       firstThree != 0xc00002 && firstThree != 0xc63364 && firstThree != 0xcb0071;
	}
	if ( address->sa_family == AF_INET6 )
	{
		const unsigned char *ip = reinterpret_cast<const sockaddr_in6 *>( address )->sin6_addr.s6_addr;
		// Global unicast, excluding transition and special-purpose ranges.
		return ( ip[0] & 0xe0 ) == 0x20 && !( ip[0] == 0x20 && ip[1] == 0x02 ) &&
		       !( ip[0] == 0x20 && ip[1] == 0x01 && ( ip[2] < 2 || ( ip[2] == 0x0d && ip[3] == 0xb8 ) ) );
	}
	return false;
}

curl_socket_t OpenPublicSocket( void *, curlsocktype purpose, struct curl_sockaddr *address )
{
	// Check the address libcurl will actually connect to, including redirect destinations.
	if ( purpose != CURLSOCKTYPE_IPCXN || !IsPublicAddress( &address->addr ) ) return CURL_SOCKET_BAD;
	return socket( address->family, address->socktype, address->protocol );
}

size_t ReceiveBody( char *data, size_t size, size_t count, void *context )
{
	auto &job = *static_cast<HttpRequest *>( context );
	const size_t bytes = size * count;
	if ( job.cancelled || bytes > kMaxBody - job.response.size() ) return 0;
	try { job.response.append( data, bytes ); }
	catch ( ... ) { return 0; }
	return bytes;
}

size_t ReceiveHeader( char *data, size_t size, size_t count, void *context )
{
	auto &job = *static_cast<HttpRequest *>( context );
	const size_t bytes = size * count;
	if ( job.cancelled || bytes > kMaxHeaders - job.responseHeaderBytes ) return 0;
	job.responseHeaderBytes += bytes;
	try
	{
		const std::string line( data, bytes );
		if ( line.compare( 0, 5, "HTTP/" ) == 0 )
		{
			job.responseHeaders.clear();
			return bytes;
		}
		const size_t colon = line.find( ':' );
		if ( colon == std::string::npos || colon == 0 ) return bytes;

		std::string name = line.substr( 0, colon );
		for ( char &ch : name ) if ( ch >= 'A' && ch <= 'Z' ) ch += 'a' - 'A';
		const size_t first = line.find_first_not_of( " \t\r\n", colon + 1 );
		const size_t last = line.find_last_not_of( " \t\r\n" );
		job.responseHeaders.emplace_back( std::move( name ),
			first == std::string::npos ? std::string() : line.substr( first, last - first + 1 ) );
	}
	catch ( ... ) { return 0; }
	return bytes;
}

int CheckCancelled( void *context, curl_off_t, curl_off_t, curl_off_t, curl_off_t )
{
	return static_cast<HttpRequest *>( context )->cancelled ? 1 : 0;
}

#ifdef __ANDROID__
std::string LoadAndroidCertificateBundle()
{
	const char *directory = "/apex/com.android.conscrypt/cacerts";
	auto closeDirectory = []( DIR *dir ) { closedir( dir ); };
	auto closeFile = []( FILE *file ) { std::fclose( file ); };
	std::unique_ptr<DIR, decltype( closeDirectory )> certificates( opendir( directory ), closeDirectory );
	if ( !certificates && ( errno == ENOENT || errno == ENOTDIR ) )
	{
		directory = "/system/etc/security/cacerts";
		certificates.reset( opendir( directory ) );
	}
	if ( !certificates ) return {};

	// Android uses old subject hashes in its filenames. OpenSSL's CApath lookup
	// uses newer hashes, so supply the system certificates as a PEM bundle instead.
	constexpr size_t maxCertificates = 1024;
	constexpr size_t maxBundleBytes = 4 * 1024 * 1024;
	const char beginMarker[] = "-----BEGIN CERTIFICATE-----";
	const char endMarker[] = "-----END CERTIFICATE-----";
	std::string bundle;
	size_t count = 0;
	for ( ;; )
	{
		errno = 0;
		const dirent *entry = readdir( certificates.get() );
		if ( !entry ) return errno ? std::string() : bundle;
		const char *name = entry->d_name;
		if ( std::strspn( name, "0123456789abcdef" ) != 8 || name[8] != '.' ||
		     name[9] == '\0' || name[9 + std::strspn( name + 9, "0123456789" )] != '\0' ) continue;
		if ( ++count > maxCertificates ) return {};

		char pem[16 * 1024];
		const std::string path = std::string( directory ) + '/' + name;
		std::unique_ptr<FILE, decltype( closeFile )> file( std::fopen( path.c_str(), "rb" ), closeFile );
		struct stat info;
		if ( !file || fstat( fileno( file.get() ), &info ) != 0 || !S_ISREG( info.st_mode ) ||
		     info.st_size <= 0 || info.st_size >= static_cast<off_t>( sizeof( pem ) ) ) return {};
		const size_t bytes = std::fread( pem, 1, sizeof( pem ) - 1, file.get() );
		if ( bytes != static_cast<size_t>( info.st_size ) || std::ferror( file.get() ) ) return {};
		pem[bytes] = '\0';
		const char *end = std::strstr( pem, endMarker );
		if ( std::strncmp( pem, beginMarker, sizeof( beginMarker ) - 1 ) != 0 || !end ) return {};
		const size_t pemBytes = end - pem + sizeof( endMarker ) - 1;
		if ( bundle.size() + pemBytes + 1 > maxBundleBytes ) return {};
		bundle.append( pem, pemBytes );
		bundle += '\n';
	}
}

bool SetAndroidTrustStore( CURL *curl )
{
	static const std::string bundle = LoadAndroidCertificateBundle();
	if ( bundle.empty() ) return false;
	curl_blob certificates = { const_cast<char *>( bundle.data() ), bundle.size(), CURL_BLOB_NOCOPY };
	return curl_easy_setopt( curl, CURLOPT_CAINFO_BLOB, &certificates ) == CURLE_OK &&
	       curl_easy_setopt( curl, CURLOPT_CAPATH, nullptr ) == CURLE_OK;
}
#endif

void RunRequest( HttpRequest &job )
{
	using Clock = std::chrono::steady_clock;
	const auto deadline = Clock::now() + std::chrono::seconds( job.timeout );
	std::string url = job.url;
	std::string method = job.method;
	bool forwardHeaders = true;
	for ( int hop = 0; hop <= kMaxRedirects && !job.cancelled; ++hop )
	{
		const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>( deadline - Clock::now() ).count();
		if ( remaining <= 0 ) return;
		HttpUrl target;
		if ( !ParseUrl( url, target ) ) return;

		std::unique_ptr<curl_slist, decltype( &curl_slist_free_all )> headers( nullptr, curl_slist_free_all );
		if ( forwardHeaders )
		{
			for ( const auto &header : job.requestHeaders )
			{
				const std::string line = header.second.empty() ? header.first + ";" : header.first + ": " + header.second;
				curl_slist *updated = curl_slist_append( headers.get(), line.c_str() );
				if ( !updated ) return;
				headers.release();
				headers.reset( updated );
			}
		}

		std::unique_ptr<CURL, decltype( &curl_easy_cleanup )> handle( curl_easy_init(), curl_easy_cleanup );
		if ( !handle ) return;
		CURL *curl = handle.get();

		job.response.clear();
		job.responseHeaders.clear();
		job.responseHeaderBytes = 0;
#if LIBCURL_VERSION_NUM >= 0x075500
		if ( curl_easy_setopt( curl, CURLOPT_PROTOCOLS_STR, "http,https" ) != CURLE_OK ) return;
#else
		if ( curl_easy_setopt( curl, CURLOPT_PROTOCOLS, static_cast<long>( CURLPROTO_HTTP | CURLPROTO_HTTPS ) ) != CURLE_OK ) return;
#endif
		if ( curl_easy_setopt( curl, CURLOPT_URL, url.c_str() ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_PROXY, "" ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_HTTP_VERSION, CURL_HTTP_VERSION_1_1 ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_NOSIGNAL, 1L ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_TIMEOUT_MS, static_cast<long>( remaining ) ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_NOPROGRESS, 0L ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_XFERINFOFUNCTION, CheckCancelled ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_XFERINFODATA, &job ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_WRITEFUNCTION, ReceiveBody ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_WRITEDATA, &job ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_HEADERFUNCTION, ReceiveHeader ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_HEADERDATA, &job ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_HTTPHEADER, headers.get() ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_USERAGENT, "HL2SB" ) != CURLE_OK ||
		     curl_easy_setopt( curl, CURLOPT_CUSTOMREQUEST, method.c_str() ) != CURLE_OK ) return;

#ifdef __ANDROID__
		if ( target.secure && !SetAndroidTrustStore( curl ) ) return;
#endif
		if ( !job.allowLocal && curl_easy_setopt( curl, CURLOPT_OPENSOCKETFUNCTION, OpenPublicSocket ) != CURLE_OK ) return;
		if ( method == "HEAD" && curl_easy_setopt( curl, CURLOPT_NOBODY, 1L ) != CURLE_OK ) return;
		if ( method == "POST" || ( method != "GET" && method != "HEAD" && !job.body.empty() ) )
		{
			if ( curl_easy_setopt( curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>( job.body.size() ) ) != CURLE_OK ||
			     curl_easy_setopt( curl, CURLOPT_POSTFIELDS, job.body.data() ) != CURLE_OK ) return;
		}

		long status = 0;
		if ( curl_easy_perform( curl ) != CURLE_OK ||
		     curl_easy_getinfo( curl, CURLINFO_RESPONSE_CODE, &status ) != CURLE_OK || !status ) return;

		if ( status != 301 && status != 302 && status != 303 && status != 307 && status != 308 )
		{
			job.status = status;
			job.error = nullptr;
			return;
		}

		char *redirect = nullptr;
		if ( curl_easy_getinfo( curl, CURLINFO_REDIRECT_URL, &redirect ) != CURLE_OK || !redirect ) return;
		HttpUrl next;
		if ( !ParseUrl( redirect, next ) || ( target.secure && !next.secure ) ) return;
		const bool switchToGet = ( status == 303 && method != "HEAD" ) ||
		                         ( ( status == 301 || status == 302 ) && method == "POST" );
		if ( target.secure != next.secure || target.port != next.port || Q_stricmp( target.host.c_str(), next.host.c_str() ) )
		{
			// A different origin must never receive the original headers or upload.
			if ( method != "GET" && method != "HEAD" && !switchToGet ) return;
			forwardHeaders = false;
		}
		if ( switchToGet ) method = "GET";
		url = redirect;
	}
}

class LuaHttpRequests : public CAutoGameSystemPerFrame
{
public:
#ifdef CLIENT_DLL
	void Update( float ) override { Pump(); }
#else
	void FrameUpdatePostEntityThink() override { Pump(); }
#endif
	bool Init() override
	{
		available = curl_global_init( CURL_GLOBAL_DEFAULT ) == CURLE_OK;
		return true;
	}
	void Shutdown() override
	{
		for ( auto &request : requests ) request->cancelled = true;
		for ( auto &request : requests ) request->worker.join();
		requests.clear();
		if ( available ) curl_global_cleanup();
		available = false;
	}
	bool Enqueue( std::unique_ptr<HttpRequest> request )
	{
		if ( !CanEnqueue() ) return false;
		HttpRequest *job = request.get();
		requests.push_back( std::move( request ) );
		try
		{
			job->worker = std::thread( [job] {
				try { RunRequest( *job ); } catch ( ... ) {}
				job->done.store( true, std::memory_order_release );
			} );
		}
		catch ( const std::system_error & )
		{
			requests.pop_back();
			return false;
		}
		return true;
	}
	void Cancel( lua_State *state )
	{
		for ( const auto &request : requests )
			if ( request->state == state )
			{
				request->cancelled = true;
				luaL_unref( state, LUA_REGISTRYINDEX, request->callback );
				request->state = nullptr;
			}
	}
	bool CanEnqueue() const { return available && requests.size() < kMaxRequests; }

private:
	bool available = false;
	void Pump()
	{
		for ( size_t i = requests.size(); i-- > 0; )
		{
			if ( !requests[i]->done.load( std::memory_order_acquire ) ) continue;
			std::unique_ptr<HttpRequest> request = std::move( requests[i] );
			requests.erase( requests.begin() + i );
			request->worker.join();
			lua_State *state = request->state;
			if ( !state ) continue;
			const int top = lua_gettop( state );
			lua_rawgeti( state, LUA_REGISTRYINDEX, request->callback );
			luaL_unref( state, LUA_REGISTRYINDEX, request->callback );
			lua_pushstring( state, request->error ? "failed" : "success" );
			lua_rawget( state, -2 );
			if ( lua_isfunction( state, -1 ) )
			{
				if ( request->error )
				{
					lua_pushstring( state, request->error );
					luasrc_pcall( state, 1, 0, 0 );
				}
				else
				{
					lua_pushinteger( state, request->status );
					lua_pushlstring( state, request->response.data(), request->response.size() );
					lua_createtable( state, 0, (int)request->responseHeaders.size() );
					for ( const auto &header : request->responseHeaders )
					{
						lua_pushlstring( state, header.second.data(), header.second.size() );
						lua_setfield( state, -2, header.first.c_str() );
					}
					luasrc_pcall( state, 3, 0, 0 );
				}
			}
			lua_settop( state, top );
		}
	}
	std::vector<std::unique_ptr<HttpRequest>> requests;
};
LuaHttpRequests s_HttpRequests;
int s_LuaHttpMainThreadKey;

bool ReadStringField( lua_State *state, const char *key, size_t limit, std::string &result, bool *present = nullptr )
{
	lua_pushstring( state, key );
	lua_rawget( state, 1 );
	size_t size = 0;
	const char *value = lua_tolstring( state, -1, &size );
	if ( present ) *present = value != nullptr;
	if ( value && size <= limit ) result.assign( value, size );
	lua_pop( state, 1 );
	return size <= limit;
}

void EncodeForm( std::string &form, const char *text, size_t bytes )
{
	const char *digits = "0123456789ABCDEF";
	for ( size_t i = 0; i < bytes; ++i )
	{
		const unsigned char c = text[i];
		if ( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) ||
		     c == '-' || c == '_' || c == '.' || c == '~' ) form += c;
		else { form += '%'; form += digits[c >> 4]; form += digits[c & 15]; }
	}
}

bool ReadOptions( lua_State *state, HttpRequest &request )
{
	std::string url, method, type;
	bool hasBody;
	if ( !ReadStringField( state, "url", kMaxUrl, url ) || url.empty() ||
	     !ReadStringField( state, "method", 12, method ) ||
	     !ReadStringField( state, "body", kMaxBody, request.body, &hasBody ) ||
	     !ReadStringField( state, "type", 256, type ) ) return false;
	for ( char &c : method ) if ( c >= 'a' && c <= 'z' ) c -= 'a' - 'A';
	if ( method.empty() ) method = "GET";
	if ( method != "GET" && method != "POST" && method != "HEAD" && method != "PUT" &&
	     method != "DELETE" && method != "PATCH" && method != "OPTIONS" ) return false;
	request.method = method;
	bool hasContentType = false;
	size_t headerBytes = 0;
	const char *fields[] = { "headers", "parameters" };
	for ( const char *field : fields )
	{
		const bool readHeaders = field == fields[0];
		std::string form;
		lua_pushstring( state, field );
		lua_rawget( state, 1 );
		const int table = lua_gettop( state );
		if ( lua_istable( state, table ) )
		{
			lua_pushnil( state );
			while ( lua_next( state, table ) )
			{
				size_t keySize, valueSize;
				const char *key = lua_type( state, -2 ) == LUA_TSTRING ? lua_tolstring( state, -2, &keySize ) : nullptr;
				const char *value = lua_tolstring( state, -1, &valueSize );
				if ( key && value )
				{
					if ( keySize + valueSize > kMaxHeaders ) { lua_pop( state, 3 ); return false; }
					if ( readHeaders )
					{
						std::string name( key, keySize );
						if ( name.empty() || name.find_first_of( "\r\n:\t " ) != std::string::npos ||
						     name.find( '\0' ) != std::string::npos || memchr( value, '\0', valueSize ) ||
						     memchr( value, '\r', valueSize ) || memchr( value, '\n', valueSize ) ||
						     !Q_stricmp( name.c_str(), "host" ) || !Q_stricmp( name.c_str(), "content-length" ) ||
						     !Q_stricmp( name.c_str(), "transfer-encoding" ) ) { lua_pop( state, 3 ); return false; }
						headerBytes += keySize + valueSize + 4;
						hasContentType |= Q_stricmp( name.c_str(), "content-type" ) == 0;
						request.requestHeaders.emplace_back( std::move( name ), std::string( value, valueSize ) );
					}
					else
					{
						if ( !form.empty() ) form += '&';
						EncodeForm( form, key, keySize ); form += '='; EncodeForm( form, value, valueSize );
					}
				}
				lua_pop( state, 1 );
				if ( headerBytes + form.size() > kMaxHeaders ) { lua_pop( state, 2 ); return false; }
			}
		}
		lua_pop( state, 1 );
		if ( !form.empty() && method == "POST" && !hasBody )
		{
			request.body = std::move( form );
			if ( type.empty() ) type = "application/x-www-form-urlencoded";
		}
		else if ( !form.empty() && ( method == "GET" || method == "HEAD" ) )
		{
			const size_t fragment = url.find( '#' );
			if ( fragment != std::string::npos ) url.erase( fragment );
			url += url.find( '?' ) == std::string::npos ? '?' : '&';
			url += form;
		}
	}
	if ( type.find_first_of( "\r\n" ) != std::string::npos || type.find( '\0' ) != std::string::npos ) return false;
	if ( !hasContentType && type.empty() && ( method == "POST" || !request.body.empty() ) )
		type = "text/plain; charset=utf-8";
	if ( !hasContentType && !type.empty() )
		request.requestHeaders.emplace_back( "Content-Type", std::move( type ) );
	request.url = std::move( url );
	HttpUrl parsed;
	if ( !ParseUrl( request.url, parsed ) ) return false;
	lua_pushliteral( state, "timeout" );
	lua_rawget( state, 1 );
	const double timeout = lua_tonumber( state, -1 );
	if ( lua_isnumber( state, -1 ) && timeout == timeout )
		request.timeout = timeout < 1 ? 1 : timeout > 3600 ? 3600 : static_cast<int>( timeout );
	lua_pop( state, 1 );
	return true;
}
}

static int HL2SB_LuaHTTP( lua_State *state )
{
	bool queued = false;
	lua_pushlightuserdata( state, &s_LuaHttpMainThreadKey );
	lua_rawget( state, LUA_REGISTRYINDEX );
	lua_State *main = lua_tothread( state, -1 );
	lua_pop( state, 1 );
	if ( main && lua_istable( state, 1 ) && !CommandLine()->FindParm( "-disablehttp" ) && s_HttpRequests.CanEnqueue() )
	{
		std::unique_ptr<HttpRequest> request( new HttpRequest );
		if ( ReadOptions( state, *request ) )
		{
			request->state = main;
#ifndef CLIENT_DLL
			request->allowLocal = engine->IsDedicatedServer() && CommandLine()->FindParm( "-allowlocalhttp" );
#endif
			// Capture the callbacks before the caller can reuse the request table.
			lua_createtable( state, 0, 2 );
			for ( const char *key : { "success", "failed" } )
			{
				lua_pushstring( state, key );
				lua_rawget( state, 1 );
				lua_setfield( state, -2, key );
			}
			const int callback = luaL_ref( state, LUA_REGISTRYINDEX );
			request->callback = callback;
			queued = s_HttpRequests.Enqueue( std::move( request ) );
			if ( !queued ) luaL_unref( state, LUA_REGISTRYINDEX, callback );
		}
	}
	lua_pushboolean( state, queued );
	return 1;
}

void HL2SB_OpenLuaHTTP( lua_State *state )
{
	lua_pushlightuserdata( state, &s_LuaHttpMainThreadKey );
	lua_pushthread( state );
	lua_rawset( state, LUA_REGISTRYINDEX );
	lua_pushcfunction( state, HL2SB_LuaHTTP );
	lua_setglobal( state, "HTTP" );
}

void HL2SB_CancelLuaHTTP( lua_State *state )
{
	lua_pushlightuserdata( state, &s_LuaHttpMainThreadKey );
	lua_pushnil( state );
	lua_rawset( state, LUA_REGISTRYINDEX );
	s_HttpRequests.Cancel( state );
}
