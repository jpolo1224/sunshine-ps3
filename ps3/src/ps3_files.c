/* File calls the C library on PS3 does not have. */
#include <errno.h>
#include <stdio.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

/* Two reads at once would move each other's position in the file */
ssize_t pread(int fd, void *to, size_t size, off_t at) {
	static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
	ssize_t n = -1;
	pthread_mutex_lock(&lock);
	if (lseek(fd, at, SEEK_SET) == at) n = read(fd, to, size);
	pthread_mutex_unlock(&lock);
	return n;
}
/* There are no links and no permissions to change */
int symlink(const char *a, const char *b) { (void)a; (void)b; errno = ENOSYS; return -1; }
ssize_t readlink(const char *p, char *b, size_t n) { (void)p; (void)b; (void)n; errno = EINVAL; return -1; }
int fchmod(int fd, mode_t m) { (void)fd; (void)m; return 0; }
long pathconf(const char *p, int name) { (void)p; (void)name; return 1024; }
/* The PS3 does not rename onto a file that is there. What the game saves is whole under its temporary name by then, and
 * is looked for there when the old one has gone. */
int __real_rename(const char *from, const char *to);
int __wrap_rename(const char *from, const char *to) {
	struct stat a, b;
	if (stat(from, &a) == 0 && S_ISREG(a.st_mode) && stat(to, &b) == 0 && S_ISREG(b.st_mode)) unlink(to);
	return __real_rename(from, to);
}
