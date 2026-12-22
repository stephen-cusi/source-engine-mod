//=============================================================================//
//
// Purpose: The Sounds library, ported from Experiment: Source
//          (src/public/lsounds.cpp).
//
//          Kept verbatim from upstream except for the adaptations listed below;
//          GMod's sound.Add / sound.Play are built on this (its `sound` table is
//          aliased onto Sounds by the Lua content).
//
//          Dropped from the port:
//            * the AudioChannel userdata and every Sounds.PlayUrl / Sounds.PlayFile
//              binding -- all of them go through Experiment's util/bassmanager,
//              which wraps the BASS audio library for URL/file streaming.  HL2SB
//              does not ship BASS, and nothing else in the library depends on it.
//            * _E.PLAY_SOUND_FLAG, which only existed to describe BASS flags.
//
//          Adapted:
//            * EmitSound() is CBaseEntity::EmitSound() here; upstream has a free
//              function of that name in SoundEmitterSystem.cpp.
//            * the recipient-filter optional argument is tested with a local
//              helper instead of lua_isrecipientfilter() (not ported).
//            * Sounds.Add read Volume twice (the first read's value was popped
//              again); only the second, which also handles the table form, is kept.
//            * Sounds.Play returned 0 after pushing the duration, so callers never
//              saw it; it returns the duration now.
//
//=============================================================================//

#include "cbase.h"
#include "luamanager.h"
#include "luasrclib.h"
#include "lsounds.h"
#include "engine/IEngineSound.h"
#include "SoundEmitterSystem/iopgmactorgender.h"
#include "mathlib/lvector.h"
#ifdef CLIENT_DLL
#include "c_recipientfilter.h"
#include "client_factorylist.h"
#include "engine/iopgmgeneratedsound.h"
#include "engine/iopgmsentencefiles.h"
#include "lc_recipientfilter.h"
#include <cmath>
#else
#include "recipientfilter.h"
#include "lrecipientfilter.h"
#include "lbaseentity_shared.h"
#include "soundent.h"
#endif

// memdbgon must be the last include file in a .cpp file!!!
#include "tier0/memdbgon.h"

extern ISoundEmitterSystemBase *soundemitterbase;

// The recipient-filter argument of Sounds.Play is optional: accept either filter
// type, and anything else means "build a PAS attenuation filter around origin".
static bool lua_issoundsrecipientfilter (lua_State *L, int idx) {
  return luaL_testudata(L, idx, "CRecipientFilter") != NULL ||
         luaL_testudata(L, idx, "CPASFilter") != NULL;
}

static bool HL2SB_SoundRange( lua_State *L, int index, float &first, float &last )
{
  index = lua_absindex( L, index );
  if ( lua_type( L, index ) == LUA_TNUMBER ) {
    first = last = (float)lua_tonumber( L, index );
  }
  else if ( lua_istable( L, index ) ) {
    lua_geti( L, index, 1 );
    lua_geti( L, index, 2 );
    first = lua_type( L, -2 ) == LUA_TNUMBER ? (float)lua_tonumber( L, -2 ) : -1.0f;
    last = lua_type( L, -1 ) == LUA_TNUMBER ? (float)lua_tonumber( L, -1 ) : first;
    lua_pop( L, 2 );
  }
  else return false;
  return first > 0.0f && last > 0.0f;
}

LUA_REGISTRATION_INIT( Sounds )

#ifndef CLIENT_DLL
// sound.GetLoudestSoundHint and NPC:GetBestSoundHint share SoundHintData.
int LuaPushSoundHint( lua_State *L, CSound *pSound )
{
    if ( !pSound )
        return 0;

    lua_createtable( L, 0, 8 );
    lua_pushvector( L, pSound->GetSoundOrigin() );
    lua_setfield( L, -2, "origin" );
    CBaseEntity::PushLuaInstanceSafe( L, pSound->m_hOwner.Get() );
    lua_setfield( L, -2, "owner" );
    CBaseEntity::PushLuaInstanceSafe( L, pSound->m_hTarget.Get() );
    lua_setfield( L, -2, "target" );
    lua_pushinteger( L, pSound->Volume() );
    lua_setfield( L, -2, "volume" );
    lua_pushinteger( L, pSound->SoundType() );
    lua_setfield( L, -2, "type" );
    lua_pushnumber( L, pSound->SoundExpirationTime() );
    lua_setfield( L, -2, "expiration" );
    lua_pushboolean( L, pSound->DoesSoundExpire() );
    lua_setfield( L, -2, "expires" );
    lua_pushinteger( L, pSound->SoundChannel() );
    lua_setfield( L, -2, "channel" );
    return 1;
}

LUA_BINDING_BEGIN( Sounds, GetLoudestSoundHint, "library", "Finds the nearest audible sound hint of the given type." )
{
    const int iType = luaL_checkint( L, 1 );
    const Vector &vecOrigin = luaL_checkvector( L, 2 );
    return LuaPushSoundHint( L, CSoundEnt::GetLoudestSoundOfType( iType, vecOrigin ) );
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Sounds, EmitHint, "library", "Emits an AI sound hint." )
{
    const int hint = luaL_checkint(L, 1);
    const Vector &position = luaL_checkvector(L, 2);
    const int volume = luaL_checkint(L, 3);
    const float duration = luaL_checknumber(L, 4);
    CSoundEnt::InsertSound(hint, position, volume, duration, lua_toentity(L, 5));
    return 0;
}
LUA_BINDING_END()
#endif

LUA_BINDING_BEGIN( Sounds, Add, "library", "Creates a sound script." )
{
    if ( !LUA_BINDING_ARGUMENT( lua_istable, 1, "soundData" ) )
    {
        luaL_argerror( L, 1, "expected table" );
        return 0;
    }

    CSoundParametersInternal parameters;

    // HL2SB GMod compat: GMod's sound.Add() table has channel/level/volume/pitch
    // all OPTIONAL (only `name` and `sound` are required), and nextbot addons
    // write the short form:
    //
    //     sound.Add( { name = "windgrinbot.hit", sound = "windgrinbot/hit.mp3" } )
    //
    // Requiring Channel turned that into "bad argument #1 to 'Add' (expected field
    // 'Channel')" on the first call -- the windgrin_npc nextbot's whole load.  A
    // missing channel is CHAN_AUTO, which is what GMod does.
    lua_getfield( L, 1, "channel" );
    if ( lua_isnumber( L, -1 ) )
        parameters.SetChannel( luaL_checknumber( L, -1 ) );
    else
        parameters.SetChannel( CHAN_AUTO );
    lua_pop( L, 1 );  // pop the channel value

    lua_getfield( L, 1, "level" );
    if ( lua_isnumber( L, -1 ) )
        parameters.SetSoundLevel( luaL_checknumber( L, -1 ) );
    else
        parameters.SetSoundLevel( SNDLVL_NORM );
    lua_pop( L, 1 );  // pop the level value

    lua_getfield( L, 1, "volume" );
    float first, last;
    if ( HL2SB_SoundRange( L, -1, first, last ) )
        parameters.SetVolume( first, last - first );
    lua_pop( L, 1 );  // pop the volume value

    lua_getfield( L, 1, "pitchstart" );
    lua_getfield( L, 1, "pitchend" );
    first = lua_type( L, -2 ) == LUA_TNUMBER ? (float)lua_tonumber( L, -2 ) : -1.0f;
    last = lua_type( L, -1 ) == LUA_TNUMBER ? (float)lua_tonumber( L, -1 ) : -1.0f;
    lua_pop( L, 2 );
    if ( first <= 0.0f || last <= 0.0f ) {
        lua_getfield( L, 1, "pitch" );
        bool valid = HL2SB_SoundRange( L, -1, first, last );
        lua_pop( L, 1 );
        if ( !valid ) first = last = -1.0f;
    }
    if ( first > 0.0f && last > 0.0f ) parameters.SetPitch( first, last - first );

    lua_getfield( L, 1, "sound" );
    if ( lua_istable( L, -1 ) )
    {
        for ( int i = 1; ; ++i ) {
            lua_geti( L, -1, i );
            if ( lua_type( L, -1 ) != LUA_TSTRING ) { lua_pop( L, 1 ); break; }
            soundemitterbase->ExpandSoundNameMacros( parameters, lua_tostring( L, -1 ) );
            lua_pop( L, 1 );
        }
    }
    else if ( lua_type( L, -1 ) == LUA_TSTRING )
    {
        soundemitterbase->ExpandSoundNameMacros( parameters, lua_tostring( L, -1 ) );
    }
    else
    {
        lua_pop( L, 1 );
        luasrc_LuaErrorMsgF( "sound.Add called without anything in the 'sound' key! (or wrong type?)\n" );
        return 0;
    }
    lua_pop( L, 1 );  // pop the sound value

    lua_getfield( L, 1, "name" );
    if ( lua_type( L, -1 ) != LUA_TSTRING ) {
        lua_pop( L, 1 );
        luasrc_LuaErrorMsgF( "sound.Add called without anything in the 'name' key! (or wrong type?)\n" );
        return 0;
    }
    const char *name = lua_tostring( L, -1 );
    if ( soundemitterbase->FindSoundScript( "scripts/sounds/lua.txt" ) != soundemitterbase->InvalidIndex() )
        soundemitterbase->AddSound( name, "scripts/sounds/lua.txt", parameters );
    else
        soundemitterbase->AddSound( name, "scripts/sounds/lua_procedural.txt", parameters );
    lua_pop( L, 1 );

    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Sounds, AddSoundOverrides, "library", "Loads sound overrides from a mounted script." )
{
    const char *name = luaL_checkstring( L, 1 );
    char path[MAX_PATH];
    if ( !name[0] || V_IsAbsolutePath( name ) || V_strlen( name ) >= sizeof( path ) )
        return 0;

    V_strncpy( path, name, sizeof( path ) );
    if ( V_RemoveDotSlashes( path ) && path[0] )
        soundemitterbase->AddSoundOverrides( path, false );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Sounds, SetActorGender, "library", "Changes the sound-script gender of a model." )
{
    const char *model = luaL_checkstring( L, 1 );
    const char *name = luaL_checkstring( L, 2 );
    gender_t gender;
    if ( !V_stricmp( name, "male" ) )
        gender = GENDER_MALE;
    else if ( !V_stricmp( name, "female" ) )
        gender = GENDER_FEMALE;
    else
        return 0;

    IOPGMActorGender *actors = static_cast< IOPGMActorGender * >(
        soundemitterbase->QueryInterface( OPGM_ACTOR_GENDER_VERSION ) );
    if ( actors )
        actors->SetActorGender( model, gender );
    return 0;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Sounds, GetProperties, "library", "Returns a sound script's properties." )
{
    const char *name = luaL_checkstring( L, 1 );
    int index = soundemitterbase->GetSoundIndex( name );
    CSoundParametersInternal *params = index == -1 ? NULL : soundemitterbase->InternalGetParametersForSound( index );
    if ( !params || params->NumSoundNames() == 0 ) return 0;
    lua_newtable( L );
    lua_pushstring( L, soundemitterbase->GetSoundName( index ) ); lua_setfield( L, -2, "name" );
    lua_pushinteger( L, params->GetChannel() ); lua_setfield( L, -2, "channel" );
    lua_pushinteger( L, params->GetSoundLevel().start ); lua_setfield( L, -2, "level" );
    float volume = params->GetVolume().start;
    float volumeRange = params->GetVolume().range;
    if ( volumeRange == 0 ) lua_pushnumber( L, volume );
    else { lua_createtable( L, 2, 0 ); lua_pushnumber( L, volume ); lua_rawseti( L, -2, 1 ); lua_pushnumber( L, volume + volumeRange ); lua_rawseti( L, -2, 2 ); }
    lua_setfield( L, -2, "volume" );
    int pitch = params->GetPitch().start, pitchRange = params->GetPitch().range;
    if ( pitchRange == 0 ) lua_pushinteger( L, pitch );
    else { lua_createtable( L, 2, 0 ); lua_pushinteger( L, pitch ); lua_rawseti( L, -2, 1 ); lua_pushinteger( L, pitch + pitchRange ); lua_rawseti( L, -2, 2 ); }
    lua_setfield( L, -2, "pitch" );
    SoundFile *files = params->GetSoundNames();
    if ( params->NumSoundNames() == 1 ) lua_pushstring( L, soundemitterbase->GetWaveName( files[0].symbol ) );
    else {
        lua_createtable( L, params->NumSoundNames(), 0 );
        for ( int i = 0; i < params->NumSoundNames(); ++i ) { lua_pushstring( L, soundemitterbase->GetWaveName( files[i].symbol ) ); lua_rawseti( L, -2, i + 1 ); }
    }
    lua_setfield( L, -2, "sound" );
    return 1;
}
LUA_BINDING_END()

LUA_BINDING_BEGIN( Sounds, GetTable, "library", "Returns registered sound script names." )
{
    lua_newtable( L );
    int output = 1;
    for ( int i = soundemitterbase->First(); i != soundemitterbase->InvalidIndex(); i = soundemitterbase->Next( i ) ) {
        if ( soundemitterbase->IsValidIndex( i ) ) { lua_pushstring( L, soundemitterbase->GetSoundName( i ) ); lua_rawseti( L, -2, output++ ); }
    }
    return 1;
}
LUA_BINDING_END()

// lua_run_cl Sounds.Play("ambient/levels/labs/teleport_alarm_loop1.wav", Vectors.Create(0, 0, 0))
//
// HL2SB GMod compat: the argument list is GMOD's, not Experiment's.
//
// This binding was ported with Experiment: Source's order --
//     ( sound, origin, entity, channel, volume, soundLevel, soundFlags,
//       pitchPercent, dsp, filter )
// but GMod's sound.Play is
//     sound.Play( sound, pos, level, pitch, volume, dsp )
// (wiki: level 75 = normal, pitch 100 = normal, volume 1 = full, dsp 0 = the
// DSP preset for the sound), and a stock GMod script calling
// sound.Play( BounceSound, pos, 75, pitch, vol ) -- which is what sent_ball's
// ENT:PhysicsCollide does -- had 75 read as an ENTITY INDEX and the pitch read
// as a CHANNEL, and the sound either went to the wrong place or was dropped.
// The reference returns nothing, so the sound duration is no longer handed
// back to the caller.
LUA_BINDING_BEGIN( Sounds, Play, "library", "Plays a sound emitting from a place in the world. GMod order: ( sound, pos, level, pitch, volume, dsp )." )
{
    const char *pszSoundName = LUA_BINDING_ARGUMENT( luaL_checkstring, 1, "soundName" );  // doc: sound script name or sound file name relative to sound/ folder
    const Vector vecOrigin = LUA_BINDING_ARGUMENT( luaL_checkvector, 2, "origin" );       // doc: position of the sound
    soundlevel_t soundLevel = LUA_BINDING_ARGUMENT_ENUM_WITH_DEFAULT( soundlevel_t, 3, SNDLVL_NORM, "soundLevel" );
    float flPitchPercent = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 4, 100, "pitchPercent" );
    float flVolume = LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 5, 1, "volume" );
    int nDSP = ( int )LUA_BINDING_ARGUMENT_WITH_DEFAULT( luaL_optnumber, 6, 0, "dsp" );

    // Not part of GMod's signature, but a few call sites in this tree and in
    // Experiment-era scripts pass a recipient filter last; keep accepting it.
    int entityIndex = SOUND_FROM_WORLD;
    lua_CRecipientFilter filter;

    if ( lua_issoundsrecipientfilter( L, 7 ) )
    {
        filter = LUA_BINDING_ARGUMENT_NILLABLE( luaL_checkrecipientfilter, 7, "filter" );
    }
    else
    {
        filter = CPASAttenuationFilter( vecOrigin, soundLevel );
    }

    EmitSound_t params;
    params.m_pSoundName = pszSoundName;
    params.m_pOrigin = &vecOrigin;
    params.m_flVolume = flVolume;
    params.m_SoundLevel = soundLevel;
    params.m_nPitch = flPitchPercent;
    params.m_nSpecialDSP = nDSP;
    params.m_flSoundTime = 0;
    params.m_bWarnOnDirectWaveReference = false;
    params.m_nChannel = CHAN_AUTO;
    params.m_nFlags = 0;

    CBaseEntity::EmitSound( filter, entityIndex, params );

    return 0;
}
LUA_BINDING_END()

static int luasrc_GlobalEmitSound( lua_State *L )
{
    const char *name = luaL_checkstring( L, 1 );
    const Vector origin = luaL_checkvector( L, 2 );
    int entity = (int)luaL_optnumber( L, 3, 0 );
    CSoundParameters soundParameters;
    const bool bHasScript = CBaseEntity::GetParametersForSound( name, soundParameters, NULL );
    EmitSound_t params;
    // Resolve a script before emission so explicit arguments can override it.
    params.m_pSoundName = bHasScript && soundParameters.soundname[0]
        ? soundParameters.soundname : name;
    params.m_pOrigin = &origin;
    params.m_nChannel = (int)luaL_optnumber( L, 4, soundParameters.channel );
    params.m_flVolume = (float)luaL_optnumber( L, 5, soundParameters.volume );
    params.m_SoundLevel = (soundlevel_t)(int)luaL_optnumber( L, 6, soundParameters.soundlevel );
    params.m_nFlags = (int)luaL_optnumber( L, 7, 0 );
    params.m_nPitch = (int)luaL_optnumber( L, 8, soundParameters.pitch );
    params.m_nSpecialDSP = (int)luaL_optnumber( L, 9, 0 );
    params.m_bWarnOnDirectWaveReference = false;
#ifndef CLIENT_DLL
    if ( entity < 0 ) entity = 0;
#endif
    lua_CRecipientFilter filter;
    if ( lua_issoundsrecipientfilter( L, 10 ) )
        filter = luaL_checkrecipientfilter( L, 10 );
    else
        filter = CPASAttenuationFilter( origin, params.m_SoundLevel );
    CBaseEntity::EmitSound( filter, entity, params );
    return 0;
}

#ifdef CLIENT_DLL
static bool s_bOPGMHasGeneratedSound;

static IOPGMGeneratedSound *OPGM_GetGeneratedSoundInterface()
{
    static IOPGMGeneratedSound *pGeneratedSound;
    if ( !pGeneratedSound )
    {
        factorylist_t factories;
        FactoryList_Retrieve( factories );
        if ( factories.appSystemFactory )
            pGeneratedSound = static_cast<IOPGMGeneratedSound *>(
                factories.appSystemFactory( OPGM_GENERATED_SOUND_VERSION, NULL ) );
    }
    return pGeneratedSound;
}

bool OPGM_IsGeneratedSound( const char *pName )
{
    if ( !s_bOPGMHasGeneratedSound )
        return false;
    IOPGMGeneratedSound *pGeneratedSound = OPGM_GetGeneratedSoundInterface();
    return pGeneratedSound && pGeneratedSound->HasGeneratedSound( pName );
}
#endif

static int OPGM_PrecacheSentenceFile( lua_State *L )
{
    size_t length;
    const char *path = luaL_checklstring( L, 1, &length );
    // Only load relative game paths, including files created under data/.
    if ( !length || length >= MAX_PATH || strlen( path ) != length ||
         path[0] == '/' || path[0] == '\\' || strstr( path, "\\\\" ) ||
         strstr( path, ".." ) || strpbrk( path, ":\n\r\t?|><\"" ) )
        return 0;

#ifdef CLIENT_DLL
    factorylist_t factories;
    FactoryList_Retrieve( factories );
    if ( factories.appSystemFactory )
    {
        IOPGMSentenceFiles *files = static_cast<IOPGMSentenceFiles *>(
            factories.appSystemFactory( OPGM_SENTENCE_FILES_VERSION, NULL ) );
        if ( files )
            files->LoadSentenceFile( path );
    }
#else
    engine->PrecacheSentenceFile( path, false );
#endif
    return 0;
}

#ifndef CLIENT_DLL
static int OPGM_PrecacheSentenceGroup( lua_State *L )
{
    enginesound->PrecacheSentenceGroup( luaL_checkstring( L, 1 ) );
    return 0;
}
#endif

static int luasrc_GlobalSoundDuration( lua_State *L )
{
    const char *name = luaL_checkstring( L, 1 );
#ifdef CLIENT_DLL
    if ( OPGM_IsGeneratedSound( name ) )
    {
        lua_pushnumber( L, enginesound->GetSoundDuration( name ) );
        return 1;
    }
#endif
    if ( !Q_stristr( name, ".wav" ) && !Q_stristr( name, ".mp3" ) )
        name = soundemitterbase->GetWavFileForSound( name, GENDER_NONE );

    lua_pushnumber( L, name ? enginesound->GetSoundDuration( name ) : 0.0f );
    return 1;
}

#ifdef CLIENT_DLL
static int16 OPGM_GeneratedSoundSample( lua_Number value )
{
    if ( !( value >= -1.0 ) )
        value = -1.0;
    if ( value > 1.0 )
        value = 1.0;
    return static_cast<int16>( value * 32767.0 );
}

LUA_BINDING_BEGIN( Sounds, Generate, "library", "Registers a client sound from mono 16-bit PCM samples." )
{
    size_t nNameLength;
    const char *pName = luaL_checklstring( L, 1, &nNameLength );
    const lua_Number sampleRate = luaL_checknumber( L, 2 );

    if ( nNameLength == 0 || V_strlen( pName ) != nNameLength )
        return 0;
    const int nSampleRate = sampleRate >= 11025 && sampleRate < 44101 ? static_cast<int>( sampleRate ) : 0;
    if ( nSampleRate != 11025 && nSampleRate != 22050 && nSampleRate != 44100 )
    {
        luasrc_LuaWarnMsgF( "sound.Generate: Invalid sample rate %.0f\n", static_cast<double>( sampleRate ) );
        return 0;
    }
    const lua_Number duration = luaL_checknumber( L, 3 );
    const int nMaxSamples = 0x1fffffff;
    if ( !( duration > 0.0 && duration <= static_cast<double>( nMaxSamples ) / nSampleRate ) )
    {
        luasrc_LuaWarnMsgF( "sound.Generate: Invalid sound length %f\n", static_cast<double>( duration ) );
        return 0;
    }
    const float flDuration = static_cast<float>( duration );
    const float flSampleCount = flDuration * nSampleRate;
    if ( !( flSampleCount > 0.0f && static_cast<double>( flSampleCount ) <= nMaxSamples ) )
        return 0;
    const int nInputType = lua_type( L, 4 );
    if ( nInputType != LUA_TFUNCTION && nInputType != LUA_TTABLE && nInputType != LUA_TSTRING )
        return luaL_typerror( L, 4, "function or table or string" );

    // Fill through the fractional tail, but expose only complete frames to the mixer.
    const int nSampleCount = static_cast<int>( std::ceil( flSampleCount ) );
    const int nMixerSampleCount = static_cast<int>( flSampleCount );
    const lua_Number loopStart = luaL_optnumber( L, 5, -1 );
    const int nLoopStart = loopStart > -1 && loopStart < nMixerSampleCount ? static_cast<int>( loopStart ) : -1;

    IOPGMGeneratedSound *pGeneratedSound = OPGM_GetGeneratedSoundInterface();
    if ( !pGeneratedSound || soundemitterbase->IsValidIndex( soundemitterbase->GetSoundIndex( pName ) ) )
        return 0;

    // Let Lua own the temporary buffer even if a sample metamethod raises an error.
    int16 *pSamples = static_cast<int16 *>( lua_newuserdata( L, sizeof( int16 ) * nSampleCount ) );
    if ( nInputType == LUA_TSTRING )
    {
        size_t nByteCount;
        const unsigned char *pBytes = reinterpret_cast<const unsigned char *>( lua_tolstring( L, 4, &nByteCount ) );
        nByteCount = MIN( nByteCount, sizeof( int16 ) * nSampleCount );
        const int nCompleteSamples = static_cast<int>( nByteCount / 2 );
        for ( int i = 0; i < nCompleteSamples; ++i )
        {
            const int value = pBytes[i * 2] | ( pBytes[i * 2 + 1] << 8 );
            pSamples[i] = static_cast<int16>( value < 32768 ? value : value - 65536 );
        }
        const int nPartialSample = nByteCount % 2 ? 1 : 0;
        if ( nPartialSample )
            pSamples[nCompleteSamples] = pBytes[nCompleteSamples * 2];
        const int nRead = nCompleteSamples + nPartialSample;
        V_memset( pSamples + nRead, 0, sizeof( int16 ) * ( nSampleCount - nRead ) );
    }
    else if ( nInputType == LUA_TTABLE )
    {
        for ( int i = 0; i < nSampleCount; ++i )
        {
            lua_geti( L, 4, i + 1 );
            pSamples[i] = lua_type( L, -1 ) == LUA_TNUMBER
                ? OPGM_GeneratedSoundSample( lua_tonumber( L, -1 ) ) : 0;
            lua_pop( L, 1 );
        }
    }
    else
    {
        for ( int i = 0; i < nSampleCount; ++i )
        {
            lua_pushvalue( L, 4 );
            lua_pushinteger( L, i );
            if ( luasrc_pcall( L, 1, 1, 0 ) != LUA_OK )
            {
                luasrc_LuaWarnMsgF( "sound.Generate: Premature end of stream.\n" );
                return 0;
            }
            pSamples[i] = OPGM_GeneratedSoundSample( lua_tonumber( L, -1 ) );
            lua_pop( L, 1 );
        }
    }
    if ( nMixerSampleCount > 0 &&
         pGeneratedSound->RegisterGeneratedSound( pName, nSampleRate, pSamples, nMixerSampleCount, nLoopStart ) )
        s_bOPGMHasGeneratedSound = true;
    return 0;
}
LUA_BINDING_END()

// HL2SB: GMod's sound.PlayFile (CLIENT only per the reference contract).  The
// implementation lives in game/client/lua/lgmodaudio.cpp; this entry only
// registers it on the Sounds library so the Lua-facing table is `sound`.
// Same local-include rule as lsrcinit's local prototypes: nothing else needs
// this header, so luasrclib.h stays untouched.
#include "../../game/client/lua/lgmodaudio.h"
LUA_BINDING_BEGIN( Sounds, PlayFile, "library", "GMod contract: streams a game file into an IGModAudioChannel (CLIENT only)." )
{
    return HL2SB_AudioPlayFile( L );
}
LUA_BINDING_END()
LUA_BINDING_BEGIN( Sounds, PlayURL, "library", "Loads HTTP(S) audio into an IGModAudioChannel (CLIENT only)." )
{
    return HL2SB_AudioPlayURL( L );
}
LUA_BINDING_END()
#endif

/*
** Open Sounds library
*/
LUALIB_API int luaopen_Sounds( lua_State *L )
{
    LUA_REGISTRATION_COMMIT_LIBRARY( Sounds );

    lua_pushcfunction( L, luasrc_GlobalEmitSound );
    lua_setglobal( L, "EmitSound" );

    lua_pushcfunction( L, luasrc_GlobalSoundDuration );
    lua_setglobal( L, "SoundDuration" );

    lua_pushcfunction( L, OPGM_PrecacheSentenceFile );
    lua_setglobal( L, "PrecacheSentenceFile" );
#ifndef CLIENT_DLL
    lua_pushcfunction( L, OPGM_PrecacheSentenceGroup );
    lua_setglobal( L, "PrecacheSentenceGroup" );
#endif

    return 1;
}
