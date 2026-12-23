#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>
#include "redsea.h"

static Srv fs;

static void
destroyfile(File *f)
{
	free(f->aux);
}

static void
fsread(Req *r)
{
	CDir *entry;
	long n;

	entry = r->fid->file->aux;
	n = RedSeaRead(fs.aux, entry, r->ofcall.data,
		r->ifcall.count, r->ifcall.offset);
	if(n < 0){
		responderror(r);
		return;
	}
	r->ofcall.count = n;
	respond(r, nil);
}

static void
fsend(Srv *s)
{
	RedSeaClose(s->aux);
}

static int
populatedir(RedSea *redsea, vlong clus, File *parent)
{
	CDir *entries, *entry, *copy;
	File *file;
	ulong mode;
	int count, i, isdir, result;
	vlong seconds;

	if(RedSeaList(redsea, clus, &entries, &count) < 0)
		return -1;
	for(i = 0; i < count; i++){
		entry = &entries[i];
		isdir = (entry->attr & RS_ATTR_DIR) != 0;
		copy = nil;
		mode = DMDIR | 0555;
		if(!isdir){
			copy = malloc(sizeof *copy);
			if(copy == nil){
				werrstr("out of memory building RedSea tree");
				goto fail;
			}
			*copy = *entry;
			mode = 0444;
		}

		file = createfile(parent, (char*)entry->name, nil, mode, copy);
		if(file == nil){
			free(copy);
			werrstr("cannot create RedSea node %s", (char*)entry->name);
			goto fail;
		}
		result = 0;
		if(isdir)
			result = populatedir(redsea, entry->clus, file);
		else
			file->length = entry->size;
			seconds = CDate2Epoch(entry->datetime);
			file->mtime = (seconds >= 0 && seconds <= 0xFFFFFFFFLL) ? seconds : 0;
		closefile(file);
		if(result < 0)
			goto fail;
	}
	free(entries);
	return 0;

fail:
	free(entries);
	return -1;
}

void
main(void)
{
	static RedSea redsea;
	char err[ERRMAX];

	if(RedSeaOpen(&redsea, "TempleOS.ISO") < 0)
		sysfatal("open TempleOS.ISO: %r");

	fs.tree = alloctree(nil, nil, DMDIR | 0555, destroyfile);
	fs.aux = &redsea;
	fs.read = fsread;
	fs.end = fsend;
	if(populatedir(&redsea, redsea.rootclus, fs.tree->root) < 0){
		rerrstr(err, sizeof err);
		freetree(fs.tree);
		RedSeaClose(&redsea);
		sysfatal("build RedSea tree: %s", err);
	}

	postmountsrv(&fs, nil, "/mnt/redsea", MREPL);
	exits(nil);
}