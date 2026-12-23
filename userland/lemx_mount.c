/* In place of /sbin/mount and /sbin/fsck: everything is on one disk, already mounted; it only has to be writable. */
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <sys/param.h>
#include <sys/mount.h>
struct hfs_args { char *fspec; unsigned uid, gid; unsigned short mask; unsigned enc; struct { int a, b; } tz; int flags, jt; void *jb; };
int main(int argc, char **argv)
{
	struct statfs fs;
	if (strstr(argv[0], "fsck") != NULL) {
		return 0;
	}
	if (statfs("/", &fs) == 0 && (fs.f_flags & MNT_RDONLY)) {
		struct hfs_args a;
		memset(&a, 0, sizeof(a));
		int r = mount("hfs", "/", MNT_UPDATE, &a);
		printf("lemx: / is %s\n", r ? strerror(errno) : "writable");
	}
	return 0;
}
