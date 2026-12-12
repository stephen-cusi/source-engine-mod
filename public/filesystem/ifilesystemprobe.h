#ifndef IFILESYSTEMPROBE_H
#define IFILESYSTEMPROBE_H

// Optional, synchronous extension. Keep the existing filesystem ABI intact.
#define FILESYSTEM_PROBE_VERSION "FileSystemProbe001"

struct FileProbe_t
{
	const char *path;
	const char *pathID;
};

class IFileSystemProbe
{
public:
	// Equivalent to testing FileExists in order. Returns -1 if none match.
	virtual int FindFirstExisting( const FileProbe_t *pFiles, int nCount ) = 0;
};

#endif
