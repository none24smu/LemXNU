/* In place of /usr/libexec/keybagd: its start-up check (--init) wants a keybag made by a Secure Enclave; the rest is Apple's. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
extern int lemx_execv(const char *path, char *const *argv) __asm__("_execv");
extern int lemx_fork(void) __asm__("_fork");
int main(int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (strstr(argv[i], "init") != NULL) {
			printf("lemx: no keybag to load\n");
			/* launchd runs nothing it has no signed list of; this is run by it, so the touch helper starts from here */
			fflush(stdout);
			if (lemx_fork() == 0) {
				static char *const touch[] = { "/usr/libexec/lemxtouchd", NULL };
				setsid();
				lemx_execv(touch[0], touch);
				_exit(1);
			}
			if (lemx_fork() == 0) {
				static char *const sh[] = { "/usr/libexec/lemxshd", NULL };      /* the PC's hand, and the log */
				setsid();
				lemx_execv(sh[0], sh);
				_exit(1);
			}
			return 0;
		}
	}
	if (lemx_fork() == 0) {
		static char *const log[] = { "/usr/libexec/lemxshd", "--log", NULL };
		setsid();
		lemx_execv(log[0], log);
		_exit(1);
	}
	lemx_execv("/usr/libexec/keybagd.apple", argv);
	return 1;
}
