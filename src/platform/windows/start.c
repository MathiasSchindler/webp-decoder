#include "win32.h"
#include "../../common/fmt.h"

#include <stdlib.h>

int main(int argc, char** argv);

void webp_start(void) {
	int argc = 0;
	WinChar** wide = CommandLineToArgvW(GetCommandLineW(), &argc);
	char** argv = wide ? calloc((size_t)argc + 1, sizeof(*argv)) : NULL;
	int converted = 0;
	if (argv) {
		for (; converted < argc; converted++) {
			const int len = WideCharToMultiByte(WIN_UTF8, WIN_WC_ERR_INVALID_CHARS, wide[converted], -1,
			                                    NULL, 0, NULL, NULL);
			if (len == 0) break;
			argv[converted] = malloc((size_t)len);
			if (!argv[converted]) break;
			if (WideCharToMultiByte(WIN_UTF8, WIN_WC_ERR_INVALID_CHARS, wide[converted], -1,
			                        argv[converted], len, NULL, NULL) == 0) break;
		}
	}

	int status = 1;
	if (argv && converted == argc) status = main(argc, argv);
	else fmt_write_str(OS_STDERR, "error: cannot initialize command-line arguments\n");
	if (argv) {
		for (int i = 0; i < argc; i++) free(argv[i]);
		free(argv);
	}
	if (wide) (void)LocalFree(wide);
	ExitProcess((uint32_t)status);
}
