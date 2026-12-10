/*
 * atomic-write FILE  -  replace FILE with stdin so that a power cut leaves
 * either the old or the new contents, never a mix or an empty file.
 *
 *   1. write stdin to FILE.tmp.<pid> in the same directory
 *   2. fsync it (the data is on the card)
 *   3. rename() it over FILE (atomic on ext4)
 *   4. fsync the directory (the rename itself is on the card)
 *
 * Applications should do the same in their own code; this tool is for
 * shell scripts:  echo "brightness=80" | atomic-write /data/app.conf
 */
#include <errno.h>
#include <fcntl.h>
#include <libgen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int die(const char *what, const char *path)
{
	fprintf(stderr, "atomic-write: %s %s: %s\n", what, path, strerror(errno));
	return 1;
}

int main(int argc, char **argv)
{
	char tmp[4096], dir[4096], buf[65536];
	ssize_t n;
	int fd, dfd;

	if (argc != 2) {
		fprintf(stderr, "usage: atomic-write FILE < data\n");
		return 2;
	}
	if (snprintf(tmp, sizeof(tmp), "%s.tmp.%d", argv[1], (int)getpid()) >= (int)sizeof(tmp))
		return 2;
	snprintf(dir, sizeof(dir), "%s", argv[1]);

	fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
	if (fd < 0)
		return die("create", tmp);
	while ((n = read(0, buf, sizeof(buf))) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			goto fail;
		}
		for (ssize_t off = 0; off < n;) {
			ssize_t w = write(fd, buf + off, n - off);
			if (w < 0) {
				if (errno == EINTR)
					continue;
				goto fail;
			}
			off += w;
		}
	}
	if (fsync(fd) || close(fd))
		goto fail;
	if (rename(tmp, argv[1])) {
		die("rename to", argv[1]);
		unlink(tmp);
		return 1;
	}
	dfd = open(dirname(dir), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (dfd < 0 || fsync(dfd))
		return die("sync directory of", argv[1]);
	close(dfd);
	return 0;

fail:
	die("write", tmp);
	unlink(tmp);
	return 1;
}
