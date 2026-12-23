#ifndef REDSEA_H
#define REDSEA_H

enum {
	CDIR_FILENAME_LEN = 38,
	RS_ATTR_READ_ONLY = 0x001,
	RS_ATTR_DIR = 0x010,
	RS_ATTR_DELETED = 0x100,
	RS_ATTR_COMPRESSED = 0x400,
	RS_ATTR_CONTIGUOUS = 0x800,
};

typedef struct CDate CDate;
typedef struct CDir CDir;
typedef struct RedSea RedSea;

struct CDate {
	u32int time;
	s32int date;
};

struct CDir {
	u16int attr;
	u8int name[CDIR_FILENAME_LEN];
	s64int clus;
	s64int size;
	CDate datetime;
};

struct RedSea {
	int fd;
	vlong rootclus;
	vlong firstblock;
	vlong end;
};

/* Open a TempleOS ISO for reading. Close it once the reader is no longer used. */
int RedSeaOpen(RedSea *fs, char *image);
void RedSeaClose(RedSea *fs);

/* On success the caller frees *entries. An empty list is nil with count zero. */
int RedSeaList(RedSea *fs, vlong clus, CDir **entries, int *count);
int RedSeaPath(RedSea *fs, char *path, CDir *entry);

/* Read stored bytes, including the original compressed bytes for .Z files. */
long RedSeaRead(RedSea *fs, CDir *entry, void *buf, long count, vlong offset);

vlong CDate2Epoch(CDate datetime);

#endif