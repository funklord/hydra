/*
 * Hydra's fuzznet host, as a program of its own (project.md,
 * #phone-call-link): what links the Hydra on the desktop with the one on the
 * phone. The first thing said over it is a telephone number to call.
 *
 * ITS OWN PROCESS, on both: fuzznet's node runs once per process, owns its
 * loop and its signals, and does not return while it serves. On Android the
 * same program ships beside the app's libraries as lib*.so, the one kind of
 * file an app may run, and the notification sorter starts it.
 *
 * Hydra speaks to it over fuzznet's local socket, as any client does. What
 * arrives for Hydra goes the other way, as a line on standard output:
 *
 *     dial +46812345678
 *
 * A NUMBER AND NOTHING ELSE. The far end takes digits after an optional
 * plus, and no * or #: those dial the network's own codes, which forward
 * calls or wipe a SIM, and the number came from a web page.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "chain/service.h"
#include "node/daemon.h"

#define NUMBER_MIN 3u
#define NUMBER_MAX 20u

static int is_number(const uint8_t *text, size_t len) {
	const size_t from = len && text[0] == '+' ? 1u : 0u;
	if (len - from < NUMBER_MIN || len - from > NUMBER_MAX)
		return 0;
	for (size_t i = from; i < len; ++i) {
		if (text[i] < '0' || text[i] > '9')
			return 0;
	}
	return 1;
}

static size_t answer_with(const char *word, uint8_t *answer, size_t cap) {
	const size_t len = strlen(word);
	if (len > cap)
		return 0;
	memcpy(answer, word, len);
	return len;
}

/* Asked by another of this person's hosts; nobody else reaches it. */
static size_t dial(void *ctx, const uint8_t *caller, const fzn_peer_t *peer,
                   const uint8_t *args, size_t args_len, uint8_t *answer, size_t cap) {
	(void)ctx;
	(void)peer;
	if (!caller) {
		fprintf(stderr, "hydra-link: warning: a number to call came from this machine, not another host; refused\n");
		return answer_with("refused", answer, cap);
	}
	if (!is_number(args, args_len)) {
		fprintf(stderr, "hydra-link: warning: what came to be called is no telephone number (%zu bytes); refused\n",
		        args_len);
		return answer_with("refused", answer, cap);
	}
	if (printf("dial %.*s\n", (int)args_len, (const char *)args) < 0 || fflush(stdout) != 0) {
		fprintf(stderr, "hydra-link: error: a number to call could not be handed to Hydra\n");
		return 0;
	}
	return answer_with("asked", answer, cap);
}

/* Whether the link stands, asked by the far end once it has been let in. */
static size_t here(void *ctx, const uint8_t *caller, const fzn_peer_t *peer,
                   const uint8_t *args, size_t args_len, uint8_t *answer, size_t cap) {
	(void)ctx;
	(void)peer;
	(void)args;
	(void)args_len;
	return caller ? answer_with("here", answer, cap) : 0;
}

/*
 * WHAT ENDS IT. Standard input is the Hydra that started it, held open and
 * never written to: closed, that Hydra is gone, however it went, and a node
 * left behind would hold the port and the store against the next one.
 */
static size_t own_fds(void *ctx, int *out, size_t cap) {
	(void)ctx;
	if (!cap)
		return 0;
	out[0] = STDIN_FILENO;
	return 1;
}

static void own_ready(void *ctx, int fd) {
	char dropped[64];
	(void)ctx;
	const ssize_t got = read(fd, dropped, sizeof(dropped));
	if (got == 0 || (got < 0 && errno != EAGAIN && errno != EINTR))
		fzn_daemon_stop();
}

static const fzn_daemon_procedure_t procedures[] = {
	{ .name = "hydrahere", .call = here, .rule = "member" },
	{ .name = "hydradial", .call = dial, .rule = "member" },
};

static const fzn_daemon_ext_t extension = {
	.procedures = procedures,
	.n_procedures = sizeof(procedures) / sizeof(procedures[0]),
	.fds = own_fds,
	.ready = own_ready,
};

int main(int argc, char **argv) {
	/* First, before anything is opened: it may execute this program again. */
	fzn_daemon_refuse_huge_pages(argv);
	const int flags = fcntl(STDIN_FILENO, F_GETFL);
	if (flags >= 0)
		fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
	return fzn_daemon_main(argc, argv, &extension);
}
