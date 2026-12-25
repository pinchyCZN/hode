/*
 * hode_mon counting layer: heap and file reads.
 *
 * Built with MON_NO_HOOKS, so the CRT calls in this file are the real
 * ones. Every block the hooks hand out carries a 16-byte header in
 * front of it; the header keeps 8-byte alignment, which is what the
 * Win32 CRT itself guarantees.
 *
 * Sizes are what the engine asked for. The header, CRT overhead and
 * stdio buffers are not counted: the Saturn build will have its own
 * allocator and its own file layer, and neither of those overheads
 * carries over.
 */

#include <stdarg.h>
#include <new>
#include "mon.h"
#include "mon_hooks.h"
#include "arena.h"

const char *const g_monCatNames[kMonCatCount] = {
	"PAF", "LVL", "SSS", "MST", "DAT", "DEM", "OTHER"
};

/* Block header -------------------------------------------------------- */

static const uint32_t kMagic = 0x4D4F4E31;	/* 'MON1' */
static const uint32_t kFreed = 0x4D4F4E30;	/* 'MON0' */

struct BlockHeader {
	uint32_t magic;
	uint32_t size;
	uint32_t id;
	uint16_t site;
	uint16_t pad;
};

/* Allocation sites ---------------------------------------------------- */

enum {
	kMaxSites = 1024,
	kSiteHashSize = 2048	/* power of two, > kMaxSites */
};

struct Site {
	const char *file;	/* __FILE__ pointer as passed; merged by name */
	int line;
	uint32_t live;
	uint32_t liveAtPeak;
	uint32_t allocs;
	uint32_t largest;
};

static Site _sites[kMaxSites];
static int _sitesCount;
static int16_t _siteHash[kSiteHashSize];	/* index + 1, 0 = empty */

static MonHeapCounters _heap;
static uint32_t _nextId = 1;
static FILE *_trace;

static int lookupSite(const char *file, int line) {
	uint32_t h = (uint32_t)(uintptr_t)file * 2654435761u + (uint32_t)line * 40503u;
	for (int probe = 0; probe < kSiteHashSize; ++probe) {
		const int slot = (h + probe) & (kSiteHashSize - 1);
		const int index = _siteHash[slot] - 1;
		if (index < 0) {
			if (_sitesCount >= kMaxSites) {
				return 0;	/* full: charge site 0 */
			}
			Site *s = &_sites[_sitesCount];
			s->file = file;
			s->line = line;
			_siteHash[slot] = (int16_t)(_sitesCount + 1);
			return _sitesCount++;
		}
		if (_sites[index].file == file && _sites[index].line == line) {
			return index;
		}
	}
	return 0;
}

static void snapshotPeak() {
	for (int i = 0; i < _sitesCount; ++i) {
		_sites[i].liveAtPeak = _sites[i].live;
	}
}

static void *trackAlloc(void *raw, size_t size, const char *file, int line) {
	if (!raw) {
		return 0;
	}
	BlockHeader *hdr = (BlockHeader *)raw;
	const int site = lookupSite(file, line);
	hdr->magic = kMagic;
	hdr->size = (uint32_t)size;
	hdr->id = _nextId++;
	hdr->site = (uint16_t)site;
	hdr->pad = 0;

	Site *s = &_sites[site];
	s->live += (uint32_t)size;
	s->allocs++;
	if (size > s->largest) {
		s->largest = (uint32_t)size;
	}
	_heap.live += (uint32_t)size;
	_heap.liveBlocks++;
	_heap.allocs++;
	if (_heap.liveBlocks > _heap.peakBlocks) {
		_heap.peakBlocks = _heap.liveBlocks;
	}
	if (size > _heap.largest) {
		_heap.largest = (uint32_t)size;
		_heap.largestFile = file;
		_heap.largestLine = line;
	}
	if (_heap.live > _heap.peak) {
		_heap.peak = _heap.live;
		snapshotPeak();
	}
	if (_trace) {
		fprintf(_trace, "a %u %u %s:%d\n", hdr->id, (unsigned)size, file, line);
	}
	return hdr + 1;
}

/*
 * Returns the header of a block the hooks allocated, or 0 for a block
 * that came from elsewhere (the CRT, or before the hooks existed).
 */
static BlockHeader *untrack(void *ptr) {
	BlockHeader *hdr = (BlockHeader *)ptr - 1;
	if (hdr->magic != kMagic) {
		return 0;
	}
	Site *s = &_sites[hdr->site];
	s->live -= hdr->size;
	_heap.live -= hdr->size;
	_heap.liveBlocks--;
	hdr->magic = kFreed;
	if (_trace) {
		fprintf(_trace, "f %u\n", hdr->id);
	}
	return hdr;
}

/* The blocks themselves come from the memory box (arena.h), which is the
 * host's heap until --arena turns it on. */
extern "C" void *mon_malloc(size_t size, const char *file, int line) {
	return trackAlloc(arena_alloc(sizeof(BlockHeader) + size), size, file, line);
}

extern "C" void *mon_calloc(size_t count, size_t size, const char *file, int line) {
	const size_t total = count * size;
	void *raw = arena_alloc(sizeof(BlockHeader) + total);
	if (raw) {
		memset((BlockHeader *)raw + 1, 0, total);
	}
	return trackAlloc(raw, total, file, line);
}

static bool _poison;

void mon_setPoison(bool on) {
	_poison = on;
}

extern "C" void mon_free(void *ptr) {
	if (!ptr) {
		return;
	}
	if (_poison && ((BlockHeader *)ptr - 1)->magic == kMagic) {
		memset(ptr, 0xDB, ((BlockHeader *)ptr - 1)->size);
	}
	BlockHeader *hdr = untrack(ptr);
	arena_free(hdr ? (void *)hdr : ptr);
}

extern "C" void *mon_realloc(void *ptr, size_t size, const char *file, int line) {
	if (!ptr) {
		return mon_malloc(size, file, line);
	}
	if (size == 0) {
		mon_free(ptr);
		return 0;
	}
	BlockHeader *hdr = (BlockHeader *)ptr - 1;
	if (hdr->magic != kMagic) {
		return arena_realloc(ptr, size);
	}
	/* Copy rather than realloc in place, so the old block's bytes are
	 * released through untrack() before the new size is charged. */
	void *fresh = mon_malloc(size, file, line);
	if (fresh) {
		memcpy(fresh, ptr, hdr->size < size ? hdr->size : size);
		mon_free(ptr);
	}
	return fresh;
}

extern "C" char *mon_strdup(const char *s, const char *file, int line) {
	const size_t len = strlen(s) + 1;
	char *p = (char *)mon_malloc(len, file, line);
	if (p) {
		memcpy(p, s, len);
	}
	return p;
}

/* C++ allocations: no file and line reach operator new. */

static const char kOperatorNew[] = "operator new";

void *operator new(size_t size) {
	void *p = mon_malloc(size ? size : 1, kOperatorNew, 0);
	if (!p) {
		throw std::bad_alloc();
	}
	return p;
}

void *operator new[](size_t size) {
	return operator new(size);
}

void operator delete(void *p) noexcept {
	mon_free(p);
}

void operator delete[](void *p) noexcept {
	mon_free(p);
}

void operator delete(void *p, size_t) noexcept {
	mon_free(p);
}

void operator delete[](void *p, size_t) noexcept {
	mon_free(p);
}

void mon_heap(MonHeapCounters *out) {
	*out = _heap;
}

void mon_heapResetPeak() {
	_heap.peak = _heap.live;
	_heap.peakBlocks = _heap.liveBlocks;
	_heap.largest = 0;
	_heap.largestFile = 0;
	_heap.largestLine = 0;
	snapshotPeak();
}

/* Files --------------------------------------------------------------- */

enum {
	kMaxOpenFiles = 32
};

struct OpenFile {
	FILE *fp;
	int cat;
	long lastEnd;	/* offset where the previous read ended, -1 = none */
};

static OpenFile _files[kMaxOpenFiles];
static MonIoCounters _io;

static int categoryOf(const char *path) {
	const char *base = path;
	for (const char *p = path; *p; ++p) {
		if (*p == '/' || *p == '\\') {
			base = p + 1;
		}
	}
	const char *dot = strrchr(base, '.');
	if (!dot) {
		return kMonCat_OTHER;
	}
	static const struct {
		const char *ext;
		int cat;
	} kExts[] = {
		{ ".paf", kMonCat_PAF }, { ".lvl", kMonCat_LVL },
		{ ".sss", kMonCat_SSS }, { ".mst", kMonCat_MST },
		{ ".dat", kMonCat_DAT }, { ".dem", kMonCat_DEM },
	};
	for (size_t i = 0; i < sizeof(kExts) / sizeof(kExts[0]); ++i) {
		if (_stricmp(dot, kExts[i].ext) == 0) {
			return kExts[i].cat;
		}
	}
	return kMonCat_OTHER;
}

static OpenFile *findFile(FILE *fp) {
	for (int i = 0; i < kMaxOpenFiles; ++i) {
		if (_files[i].fp == fp) {
			return &_files[i];
		}
	}
	return 0;
}

extern "C" FILE *mon_fopen(const char *path, const char *mode) {
	FILE *fp = fopen(path, mode);
	if (fp && mode[0] == 'r') {
		OpenFile *f = findFile(0);
		if (f) {
			f->fp = fp;
			f->cat = categoryOf(path);
			f->lastEnd = -1;
		}
	}
	return fp;
}

extern "C" size_t mon_fread(void *ptr, size_t size, size_t count, FILE *fp) {
	OpenFile *f = findFile(fp);
	const long pos = f ? ftell(fp) : 0;
	const size_t got = fread(ptr, size, count, fp);
	if (f) {
		const uint32_t bytes = (uint32_t)(got * size);
		if (pos != f->lastEnd) {
			_io.seeks[f->cat]++;
		}
		_io.bytes[f->cat] += bytes;
		_io.reads[f->cat]++;
		f->lastEnd = pos + (long)bytes;
	}
	return got;
}

extern "C" int mon_fclose(FILE *fp) {
	OpenFile *f = findFile(fp);
	if (f) {
		f->fp = 0;
	}
	return fclose(fp);
}

void mon_io(MonIoCounters *out) {
	*out = _io;
}

/* Trace and report ---------------------------------------------------- */

void mon_trackInit(const char *tracePath) {
	if (tracePath) {
		_trace = fopen(tracePath, "w");
	}
}

void mon_trackShutdown() {
	if (_trace) {
		fclose(_trace);
		_trace = 0;
	}
}

void mon_traceMark(const char *fmt, ...) {
	if (!_trace) {
		return;
	}
	va_list va;
	va_start(va, fmt);
	fputs("m ", _trace);
	vfprintf(_trace, fmt, va);
	fputc('\n', _trace);
	va_end(va);
}

static const char *baseName(const char *path) {
	const char *base = path;
	for (const char *p = path; *p; ++p) {
		if (*p == '/' || *p == '\\') {
			base = p + 1;
		}
	}
	return base;
}

struct MergedSite {
	const char *file;
	int line;
	uint32_t liveAtPeak;
	uint32_t allocs;
	uint32_t largest;
};

static int compareMerged(const void *a, const void *b) {
	const uint32_t x = ((const MergedSite *)a)->liveAtPeak;
	const uint32_t y = ((const MergedSite *)b)->liveAtPeak;
	return x < y ? 1 : (x > y ? -1 : 0);
}

void mon_reportSites(FILE *fp, int maxSites) {
	static MergedSite merged[kMaxSites];
	int count = 0;
	for (int i = 0; i < _sitesCount; ++i) {
		const char *name = baseName(_sites[i].file);
		int j = 0;
		while (j < count && !(merged[j].line == _sites[i].line && strcmp(merged[j].file, name) == 0)) {
			++j;
		}
		if (j == count) {
			merged[count].file = name;
			merged[count].line = _sites[i].line;
			merged[count].liveAtPeak = 0;
			merged[count].allocs = 0;
			merged[count].largest = 0;
			++count;
		}
		merged[j].liveAtPeak += _sites[i].liveAtPeak;
		merged[j].allocs += _sites[i].allocs;
		if (_sites[i].largest > merged[j].largest) {
			merged[j].largest = _sites[i].largest;
		}
	}
	qsort(merged, count, sizeof(MergedSite), compareMerged);
	for (int i = 0; i < count && i < maxSites; ++i) {
		if (merged[i].liveAtPeak == 0) {
			break;
		}
		fprintf(fp, "SITE site=%s:%d at_peak=%u allocs=%u largest=%u\n",
		        merged[i].file, merged[i].line, merged[i].liveAtPeak,
		        merged[i].allocs, merged[i].largest);
	}
}
