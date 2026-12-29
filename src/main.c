#include "driver/build.h"

#include <stdio.h>
#include <string.h>

static void print_usage(void) {
    puts("Cz-lang compiler v1.0.0");
    puts("Pemakaian:");
    puts("  cz init [dir]");
    puts("  cz preview [file.czi|file.cz|cz.toml] [--headless-test]");
    puts("  cz build [file.cz|file.czi|cz.toml] [--target=win-x64|linux-x64|linux-arm64] [--asm=auto|nasm|ml64] [--mode=cli|gui] [--opt=0|1] [--out=<path>]");
    puts("  cz run [file.cz|file.czi|cz.toml] [opsi build]");
    puts("  cz emit-asm [file.cz|file.czi|cz.toml] [--target=win-x64|linux-x64|linux-arm64] [--asm=auto|nasm|ml64] [--opt=0|1] [--out=<path>]");
    puts("  cz test [dir] [--opt=0|1]");
    puts("  cz --help | --version");
}

static bool starts_with(const char *s, const char *prefix) {
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage();
        return 1;
    }

    BuildOptions opts;
    memset(&opts, 0, sizeof(opts));
    opts.target = "win-x64";
    opts.asm_tool = ASM_TOOL_AUTO;
    opts.subsystem = SUBSYSTEM_CONSOLE;
    opts.opt_level = 1;

    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        puts("cz 1.0.0");
        return 0;
    }
    if (strcmp(cmd, "build") == 0)         opts.cmd = CMD_BUILD;
    else if (strcmp(cmd, "run") == 0)      opts.cmd = CMD_RUN;
    else if (strcmp(cmd, "emit-asm") == 0) opts.cmd = CMD_EMIT_ASM;
    else if (strcmp(cmd, "test") == 0)     opts.cmd = CMD_TEST;
    else if (strcmp(cmd, "init") == 0)     opts.cmd = CMD_INIT;
    else if (strcmp(cmd, "preview") == 0)  opts.cmd = CMD_PREVIEW;
    else {
        fprintf(stderr, "error[CZ072]: subperintah tidak dikenal: %s\n", cmd);
        print_usage();
        return 1;
    }

    for (int i = 2; i < argc; i++) {
        const char *arg = argv[i];
        if (starts_with(arg, "--target="))    { opts.target = arg + strlen("--target="); opts.target_explicit = true; }
        else if (starts_with(arg, "--out="))  opts.out_path = arg + strlen("--out=");
        else if (strcmp(arg, "--asm=auto") == 0) opts.asm_tool = ASM_TOOL_AUTO;
        else if (strcmp(arg, "--asm=nasm") == 0) opts.asm_tool = ASM_TOOL_NASM;
        else if (strcmp(arg, "--asm=ml64") == 0) opts.asm_tool = ASM_TOOL_ML64;
        else if (strcmp(arg, "--mode=cli") == 0) { opts.subsystem = SUBSYSTEM_CONSOLE; opts.mode_explicit = true; }
        else if (strcmp(arg, "--mode=gui") == 0) { opts.subsystem = SUBSYSTEM_WINDOWS; opts.mode_explicit = true; }
        else if (strcmp(arg, "--opt=0") == 0)    { opts.opt_level = 0; opts.opt_explicit = true; }
        else if (strcmp(arg, "--opt=1") == 0)    { opts.opt_level = 1; opts.opt_explicit = true; }
        else if (strcmp(arg, "--headless-test") == 0) opts.headless_test = true;
        else if (arg[0] == '-') {
            fprintf(stderr, "error[CZ072]: flag tidak dikenal: %s\n", arg);
            return 1;
        } else if (!opts.input_path) {
            opts.input_path = arg;
        } else {
            fprintf(stderr, "error[CZ072]: argumen posisional berlebih: %s\n", arg);
            return 1;
        }
    }

    return driver_execute(&opts);
}
