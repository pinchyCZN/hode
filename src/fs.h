
#ifndef FS_H__
#define FS_H__

#include <stdint.h>
#include <stdio.h>

struct FileSystem {

	virtual ~FileSystem() {}

	virtual FILE *openAssetFile(const char *filename) = 0;
	virtual FILE *openSaveFile(const char *filename, bool write) = 0;
	virtual int closeFile(FILE *) = 0;

	// A hint: these ranges of fp - byte offsets and sizes in the file -
	// are likely to be read soon, in this order, and may be read ahead.
	// It replaces the last hint. A platform that reads slowly - the
	// Saturn's CD - fetches them while the game waits; the others need
	// not (docs/saturn_engine.txt 9).
	virtual void prefetch(FILE *fp, const uint32_t *offsets, const uint32_t *sizes, int count) {
		(void)fp; (void)offsets; (void)sizes; (void)count;
	}
	// How many of the size bytes at offset in fp a read would get now,
	// without waiting on the drive: those read ahead (prefetch()). The
	// game reads in the background no more than this (docs/menu.txt 3).
	virtual uint32_t readable(FILE *fp, uint32_t offset, uint32_t size) {
		(void)fp; (void)offset;
		return size;
	}
};

struct FileSystem *FileSystem_Android_create(const char *dataPath, const char *savePath);
struct FileSystem *FileSystem_POSIX_create(const char *dataPath, const char *savePath);
struct FileSystem *FileSystem_ZipInstaller_create(const char *dataPath, const char *savePath);

#endif // FS_H__
