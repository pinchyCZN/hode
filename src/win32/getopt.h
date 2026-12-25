/*
 * Minimal getopt_long for the PC build.
 *
 * Supports exactly what main.cpp asks of it: long options only (an
 * empty short-option string), each with a required argument, given as
 * "--name=value" or "--name value". Parsing stops at the first
 * argument that is not a long option, as POSIX getopt does.
 */

#ifndef WIN32_GETOPT_H__
#define WIN32_GETOPT_H__

#include <stdio.h>
#include <string.h>

#define no_argument		0
#define required_argument	1
#define optional_argument	2

struct option {
	const char *name;
	int has_arg;
	int *flag;
	int val;
};

static char *optarg = 0;
static int optind = 1;

static inline int getopt_long(int argc, char *const argv[],
                              const char *optstring,
                              const struct option *longopts,
                              int *longindex) {
	(void)optstring;
	optarg = 0;
	if (optind >= argc) {
		return -1;
	}
	const char *arg = argv[optind];
	if (arg[0] != '-' || arg[1] != '-' || arg[2] == 0) {
		return -1;
	}
	++optind;
	const char *name = arg + 2;
	const char *eq = strchr(name, '=');
	const size_t len = eq ? (size_t)(eq - name) : strlen(name);
	for (int i = 0; longopts[i].name; ++i) {
		const char *opt = longopts[i].name;
		if (strlen(opt) != len || strncmp(opt, name, len) != 0) {
			continue;
		}
		if (longindex) {
			*longindex = i;
		}
		if (longopts[i].has_arg != no_argument) {
			if (eq) {
				optarg = (char *)(eq + 1);
			} else if (longopts[i].has_arg == required_argument) {
				if (optind >= argc) {
					fprintf(stderr, "%s: option '--%s' requires "
					        "an argument\n", argv[0], opt);
					return '?';
				}
				optarg = argv[optind++];
			}
		}
		if (longopts[i].flag) {
			*longopts[i].flag = longopts[i].val;
			return 0;
		}
		return longopts[i].val;
	}
	fprintf(stderr, "%s: unrecognized option '%s'\n", argv[0], arg);
	return '?';
}

#endif /* WIN32_GETOPT_H__ */
