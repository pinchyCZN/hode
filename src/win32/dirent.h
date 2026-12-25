/*
 * Minimal POSIX <dirent.h> over FindFirstFile/FindNextFile.
 *
 * Covers what fs_posix.cpp uses: opendir, readdir, closedir and
 * dirent::d_name. Names are returned in the ANSI code page.
 */

#ifndef WIN32_DIRENT_H__
#define WIN32_DIRENT_H__

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef ARRAYSIZE	/* winnt.h's; intern.h defines the engine's own */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct dirent {
	char d_name[MAX_PATH];
};

struct DIR {
	HANDLE handle;
	WIN32_FIND_DATAA data;
	bool first;		/* data holds an entry readdir has not returned */
	struct dirent entry;
};

static inline DIR *opendir(const char *path) {
	char pattern[MAX_PATH];
	_snprintf_s(pattern, sizeof(pattern), _TRUNCATE, "%s\\*", path);
	DIR *d = (DIR *)calloc(1, sizeof(DIR));
	if (!d) {
		return 0;
	}
	d->handle = FindFirstFileA(pattern, &d->data);
	if (d->handle == INVALID_HANDLE_VALUE) {
		free(d);
		return 0;
	}
	d->first = true;
	return d;
}

static inline struct dirent *readdir(DIR *d) {
	if (!d->first) {
		if (!FindNextFileA(d->handle, &d->data)) {
			return 0;
		}
	}
	d->first = false;
	strncpy_s(d->entry.d_name, sizeof(d->entry.d_name),
	          d->data.cFileName, _TRUNCATE);
	return &d->entry;
}

static inline int closedir(DIR *d) {
	FindClose(d->handle);
	free(d);
	return 0;
}

#endif /* WIN32_DIRENT_H__ */
