#ifndef HL2SB_ADDONLIST_H
#define HL2SB_ADDONLIST_H

#include "tier1/strtools.h"

// addons_disabled.txt stores one addon name per line.
inline const char *HL2SB_ParseDisabledAddonName( char *line )
{
	if ( !V_strncmp( line, "\xEF\xBB\xBF", 3 ) )
		line += 3;
	while ( *line == ' ' || *line == '\t' )
		++line;
	if ( !*line || *line == '\r' || *line == '\n' || *line == '#' || *line == ';' )
		return NULL;

	char *end = line + V_strlen( line );
	while ( end > line && ( end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n' ) )
		--end;
	*end = '\0';
	return line;
}

#endif // HL2SB_ADDONLIST_H
