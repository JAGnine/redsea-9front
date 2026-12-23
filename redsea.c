#include <u.h>
#include <libc.h>
#include "redsea.h"

enum {
	UNIX_CDATE_DAYS = 719527,
	BlockSize = 512,
	EntrySize = 64,
	BootBlock = 88,
};

static uvlong
le(uchar *p, int n)
{
	uvlong value;
	int i;

	value = 0;
	for(i = n - 1; i >= 0; i--)
		value = (value << 8) | p[i];
	return value;
}

static vlong
le64(uchar *p)
{
	uvlong value;

	value = le(p, 8);
	if(value >> 63)
		return -1 - (vlong)~value;
	return value;
}

/* Return the image offset of a contiguous extent after checking its bounds. */
static vlong
extent(RedSea *fs, vlong block, vlong size)
{
	vlong offset;

	if(block < fs->firstblock || block >= fs->end / BlockSize || size < 0){
		werrstr("invalid RedSea extent");
		return -1;
	}
	offset = block * BlockSize;
	if(size > fs->end - offset){
		werrstr("RedSea extent extends beyond volume");
		return -1;
	}
	return offset;
}

static int
readexact(int fd, void *buf, long count, vlong offset)
{
	long n;
	uchar *p;

	p = buf;
	while(count > 0){
		n = pread(fd, p, count, offset);
		if(n < 0)
			return -1;
		if(n == 0){
			werrstr("unexpected end of RedSea image");
			return -1;
		}
		p += n;
		count -= n;
		offset += n;
	}
	return 0;
}

static void
decodeentry(CDir *entry, uchar *raw)
{
	entry->attr = le(raw, 2);
	memmove(entry->name, raw + 2, sizeof entry->name);
	entry->clus = le64(raw + 40);
	entry->size = le64(raw + 48);
	entry->datetime.time = le(raw + 56, 4);
	entry->datetime.date = le(raw + 60, 4);
}

int
RedSeaOpen(RedSea *fs, char *image)
{
	uchar boot[BlockSize];
	char error[ERRMAX];
	Dir *st;
	vlong first, root, sectors, length, offset;

	fs->fd = open(image, OREAD);
	if(fs->fd < 0)
		return -1;

	st = dirfstat(fs->fd);
	if(st == nil)
		goto fail;
	length = st->length;
	free(st);

	offset = (vlong)BootBlock * BlockSize;
	if(readexact(fs->fd, boot, sizeof boot, offset) < 0)
		goto fail;
	if(boot[3] != 0x88 || le(boot + 510, 2) != 0xaa55){
		werrstr("invalid RedSea signatures");
		goto fail;
	}

	first = le64(boot + 8);
	sectors = le64(boot + 16);
	root = le64(boot + 24);
	if(first != BootBlock || sectors <= 0 ||
	   length < offset || sectors > (length - offset) / BlockSize){
		werrstr("invalid RedSea volume bounds");
		goto fail;
	}

	fs->firstblock = first;
	fs->end = offset + sectors * BlockSize;
	fs->rootclus = root;
	if(extent(fs, root, BlockSize) < 0)
		goto fail;
	return 0;

fail:
	rerrstr(error, sizeof error);
	RedSeaClose(fs);
	werrstr("%s", error);
	return -1;
}

void
RedSeaClose(RedSea *fs)
{
	if(fs->fd >= 0){
		close(fs->fd);
		fs->fd = -1;
	}
}

static int
dirhead(RedSea *fs, vlong clus, CDir *self)
{
	uchar raw[EntrySize];
	vlong offset;

	offset = extent(fs, clus, sizeof raw);
	if(offset < 0 || readexact(fs->fd, raw, sizeof raw, offset) < 0)
		return -1;
	decodeentry(self, raw);
	if(!(self->attr & RS_ATTR_DIR) || (self->attr & RS_ATTR_DELETED) ||
	   self->size < BlockSize || self->size % BlockSize != 0){
		werrstr("invalid RedSea directory header");
		return -1;
	}
	if(extent(fs, clus, self->size) < 0)
		return -1;
	return 0;
}

int
RedSeaList(RedSea *fs, vlong clus, CDir **entries, int *count)
{
	uchar raw[EntrySize];
	CDir self, *list;
	vlong offset, slots, i;
	int used;

	*entries = nil;
	*count = 0;
	if(dirhead(fs, clus, &self) < 0)
		return -1;
	slots = self.size / EntrySize;
	if(slots > 0x7fffffff || (uvlong)slots > (ulong)-1 / sizeof *list){
		werrstr("RedSea directory is too large");
		return -1;
	}
	list = malloc((ulong)slots * sizeof *list);
	if(list == nil){
		werrstr("out of memory listing RedSea directory");
		return -1;
	}

	offset = clus * BlockSize;
	used = 0;
	/* The first slot describes this directory. Expose children only. */
	for(i = 1; i < slots; i++){
		if(readexact(fs->fd, raw, sizeof raw, offset + i * EntrySize) < 0)
			goto fail;
		if(raw[2] == 0)
			break;
		if(le(raw, 2) & RS_ATTR_DELETED)
			continue;
		if(memchr(raw + 2, 0, CDIR_FILENAME_LEN) == nil){
			werrstr("unterminated name in RedSea directory");
			goto fail;
		}
		if(raw[2] == '.' && raw[3] == '.' && raw[4] == 0)
			continue;
		decodeentry(&list[used++], raw);
	}
	if(used == 0){
		free(list);
		list = nil;
	}
	*entries = list;
	*count = used;
	return 0;

fail:
	free(list);
	return -1;
}

int
RedSeaPath(RedSea *fs, char *path, CDir *entry)
{
	CDir *stack, *list;
	char *end;
	ulong capacity, depth;
	long len;
	int i, count, result;

	if(*path == 0){
		werrstr("empty RedSea path");
		return -1;
	}
	/* A one-character component needs two bytes with its separator. */
	capacity = strlen(path) / 2 + 2;
	stack = calloc(capacity, sizeof *stack);
	if(stack == nil){
		werrstr("out of memory resolving RedSea path");
		return -1;
	}

	result = -1;
	depth = 0;
	if(dirhead(fs, fs->rootclus, &stack[0]) < 0)
		goto done;
	stack[0].clus = fs->rootclus;
	strcpy((char*)stack[0].name, ".");

	while(*path != 0){
		if(*path == '/'){
			if(!(stack[depth].attr & RS_ATTR_DIR)){
				werrstr("not a RedSea directory");
				goto done;
			}
			path++;
			continue;
		}
		end = path;
		while(*end != 0 && *end != '/')
			end++;
		len = end - path;
		if(len >= CDIR_FILENAME_LEN){
			werrstr("RedSea name is too long");
			goto done;
		}
		if(len == 2 && path[0] == '.' && path[1] == '.'){
			if(depth > 0)
				depth--;
		}else if(len != 1 || path[0] != '.'){
			if(RedSeaList(fs, stack[depth].clus, &list, &count) < 0)
				goto done;
			for(i = 0; i < count; i++){
				if(strncmp((char*)list[i].name, path, len) == 0 &&
				   list[i].name[len] == 0)
					break;
			}
			if(i < count)
				stack[++depth] = list[i];
			free(list);
			if(i == count){
				werrstr("RedSea path not found: %.*s", (int)len, path);
				goto done;
			}
		}
		path = end;
	}
	*entry = stack[depth];
	result = 0;

done:
	free(stack);
	return result;
}

long
RedSeaRead(RedSea *fs, CDir *entry, void *buf, long count, vlong offset)
{
	vlong start, remaining;
	long n;

	if(count < 0 || offset < 0 || entry->size < 0){
		werrstr("invalid RedSea read range");
		return -1;
	}
	if(entry->attr & RS_ATTR_DIR){
		werrstr("cannot read a RedSea directory as a file");
		return -1;
	}
	if(count == 0 || offset >= entry->size)
		return 0;

	start = extent(fs, entry->clus, entry->size);
	if(start < 0)
		return -1;
	remaining = entry->size - offset;
	if(count > remaining)
		count = remaining;
	n = pread(fs->fd, buf, count, start + offset);
	if(n == 0){
		werrstr("unexpected end of RedSea image");
		return -1;
	}
	return n;
}

vlong
CDate2Epoch(CDate datetime)
{
	vlong d, s;

	d = (vlong)datetime.date - UNIX_CDATE_DAYS;
	s = ((uvlong)datetime.time * 86400) >> 32;
	return d * 86400 + s;
}