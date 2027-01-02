#include "driver/build.h"
#include "driver/fmt.h"
#include "driver/lsp.h"
#include "driver/pkg.h"
#include "driver/tools_extra.h"

#include <stdio.h>
#include <string.h>

static void print_usage(void) {
    puts("Cz-lang compiler v8.5.0");
    puts("Pemakaian:");
    puts("  cz init [dir]");
    puts("  cz preview [file.czi|file.cz|cz.toml] [--headless-test]");
    puts("  cz design [file.czi|file.cz|cz.toml] [--headless-test]");
    puts("  cz fmt [file.cz|file.czi|dir] [--check]");
    puts("  cz lsp [--self-test]");
    puts("  cz pkg <list|add <nama> <path>|add <nama> --git=<url> [--ref=<ref>]|fetch <nama> --registry=<url_atau_dir> [--version=<semver>]|publish <nama> <ver> <file.cz> --registry=<dir>|lock|verify> [--manifest=cz.toml]");
    puts("  cz build [file.cz|file.czi|cz.toml] [--target=win-x64|win-x86|win-arm64|linux-x64|linux-x86|linux-arm64|android-arm64|android-x64|macos-x64|macos-arm64|wasm32] [--asm=auto|nasm|ml64|direct] [--direct] [--mode=cli|gui|dll|so|dylib|shared] [--exports=<fn1,fn2>] [--ui=wire|cairo|auto] [--opt=0|1|2|3|s|z] [--safe] [--borrow-check] [--aslr] [-g|--debug] [--strip] [--bindgen] [--no-rsrc] [--app-name=<nama>] [--app-version=<x.y.z.w>] [--company=<nama>] [--icon=<file.ico>] [-o <path>|--out=<path>]");
    puts("  cz run [file.cz|file.czi|cz.toml] [opsi build]");
    puts("  cz emit-asm [file.cz|file.czi|cz.toml] [--target=win-x64|win-x86|linux-x64|linux-x86|linux-arm64] [--asm=auto|nasm|ml64] [--opt=0|1] [--out=<path>]");
    puts("  cz test [dir] [--opt=0|1] [--filter=<substr>] [--junit=<out.xml>] [--json=<out.json>]");
    puts("  cz bench <file.cz> [--iters=N] [--warmup=W] [--opt=0|1|2|3] [--target=<t>]");
    puts("  cz doc [file.cz|dir] [-o <out.md>|--out=<out.md>]");
    puts("  cz bindgen-c <header.h> [--lib=<nama>] [-o <out.cz>|--out=<out.cz>]");
    puts("  cz emit-android-host -o <dir>");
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
#ifdef _WIN32
    opts.target = "win-x64";
#else
    opts.target = "linux-x64";
#endif
    opts.asm_tool = ASM_TOOL_DIRECT;
    opts.subsystem = SUBSYSTEM_CONSOLE;
    opts.opt_level = 1;

    const char *cmd = argv[1];
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "help") == 0) {
        print_usage();
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-v") == 0) {
        puts("cz 8.5.0");
        return 0;
    }
    if (strcmp(cmd, "lsp") == 0) {
        bool st = (argc >= 3 && strcmp(argv[2], "--self-test") == 0);
        return driver_lsp(st);
    }
    if (strcmp(cmd, "fmt") == 0) {
        bool chk = false;
        const char *fp = NULL;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--check") == 0) chk = true;
            else if (argv[i][0] == '-') { fprintf(stderr, "error[CZ072]: flag tidak dikenal: %s\n", argv[i]); return 1; }
            else fp = argv[i];
        }
        return driver_fmt(fp, chk);
    }
    if (strcmp(cmd, "pkg") == 0) {
        return driver_pkg(argc - 2, (const char *const *)(argv + 2));
    }
    if (strcmp(cmd, "doc") == 0) {
        return driver_doc(argc - 2, (const char *const *)(argv + 2));
    }
    if (strcmp(cmd, "bench") == 0) {
        return driver_bench(argc - 2, (const char *const *)(argv + 2));
    }
    if (strcmp(cmd, "bindgen-c") == 0) {
        return driver_bindgen_c(argc - 2, (const char *const *)(argv + 2));
    }
    if (strcmp(cmd, "emit-android-host") == 0) {
        return driver_emit_android_host(argc - 2, (const char *const *)(argv + 2));
    }
    if (strcmp(cmd, "build") == 0)         opts.cmd = CMD_BUILD;
    else if (strcmp(cmd, "run") == 0)      opts.cmd = CMD_RUN;
    else if (strcmp(cmd, "emit-asm") == 0) opts.cmd = CMD_EMIT_ASM;
    else if (strcmp(cmd, "test") == 0)     opts.cmd = CMD_TEST;
    else if (strcmp(cmd, "init") == 0)     opts.cmd = CMD_INIT;
    else if (strcmp(cmd, "preview") == 0)  opts.cmd = CMD_PREVIEW;
    else if (strcmp(cmd, "design") == 0)   opts.cmd = CMD_DESIGN;
    else {
        fprintf(stderr, "error[CZ072]: subperintah tidak dikenal: %s\n", cmd);
        print_usage();
        return 1;
    }

    for (int i = 2; i < argc; i++) {
        const char *arg = argv[i];
        if (starts_with(arg, "--target="))    { opts.target = arg + strlen("--target="); opts.target_explicit = true; }
        else if (starts_with(arg, "--out="))  opts.out_path = arg + strlen("--out=");
        else if (starts_with(arg, "-o="))     opts.out_path = arg + strlen("-o=");
        else if (strcmp(arg, "-o") == 0) {
            if (i + 1 >= argc) {
                fprintf(stderr, "error[CZ072]: flag -o membutuhkan path output\n");
                return 1;
            }
            opts.out_path = argv[++i];
        }
        else if (strcmp(arg, "--asm=auto") == 0) opts.asm_tool = ASM_TOOL_AUTO;
        else if (strcmp(arg, "--asm=nasm") == 0) opts.asm_tool = ASM_TOOL_NASM;
        else if (strcmp(arg, "--asm=ml64") == 0) opts.asm_tool = ASM_TOOL_ML64;
        else if (strcmp(arg, "--asm=direct") == 0 || strcmp(arg, "--direct") == 0) opts.asm_tool = ASM_TOOL_DIRECT;
        else if (strcmp(arg, "--mode=cli") == 0) { opts.subsystem = SUBSYSTEM_CONSOLE; opts.mode_explicit = true; }
        else if (strcmp(arg, "--mode=gui") == 0) { opts.subsystem = SUBSYSTEM_WINDOWS; opts.mode_explicit = true; }
        else if (strcmp(arg, "--mode=dll") == 0 || strcmp(arg, "--mode=shared") == 0 ||
                 strcmp(arg, "--mode=so") == 0  || strcmp(arg, "--mode=dylib") == 0) {
            opts.subsystem = SUBSYSTEM_SHARED;
            opts.mode_explicit = true;
        }
        else if (starts_with(arg, "--exports=")) opts.exports_filter = arg + strlen("--exports=");
        else if (strcmp(arg, "--ui=wire") == 0)  opts.ui_mode = LINUX_UI_WIRE;
        else if (strcmp(arg, "--ui=cairo") == 0) opts.ui_mode = LINUX_UI_CAIRO;
        else if (strcmp(arg, "--ui=auto") == 0)  opts.ui_mode = LINUX_UI_AUTO;
        else if (strcmp(arg, "--opt=0") == 0)    { opts.opt_level = 0; opts.opt_explicit = true; }
        else if (strcmp(arg, "--opt=1") == 0)    { opts.opt_level = 1; opts.opt_explicit = true; }
        else if (strcmp(arg, "--opt=2") == 0)    { opts.opt_level = 2; opts.opt_explicit = true; }
        else if (strcmp(arg, "--opt=3") == 0)    { opts.opt_level = 3; opts.opt_explicit = true; }
        else if (strcmp(arg, "--opt=s") == 0 || strcmp(arg, "--opt=z") == 0) { opts.opt_level = 2; opts.opt_explicit = true; }
        else if (strcmp(arg, "--aslr") == 0)     opts.aslr = true;
        else if (strcmp(arg, "--safe") == 0)     opts.safe_mode = true;
        else if (strcmp(arg, "--borrow-check") == 0) opts.borrow_check = true;
        else if (strcmp(arg, "--no-rsrc") == 0)  { opts.no_rsrc = true; opts.rsrc_explicit = true; }
        else if (strcmp(arg, "-g") == 0 || strcmp(arg, "--debug") == 0) opts.debug_info = true;
        else if (strcmp(arg, "--strip") == 0) opts.strip_symbols = true;
        else if (strcmp(arg, "--bindgen") == 0) opts.bindgen = true;
        else if (starts_with(arg, "--app-name="))    opts.app_name = arg + strlen("--app-name=");
        else if (starts_with(arg, "--app-version=")) opts.app_version = arg + strlen("--app-version=");
        else if (starts_with(arg, "--company="))     opts.app_company = arg + strlen("--company=");
        else if (starts_with(arg, "--icon="))        opts.icon_path = arg + strlen("--icon=");
        else if (starts_with(arg, "--filter="))      opts.test_filter = arg + strlen("--filter=");
        else if (starts_with(arg, "--junit="))       opts.test_junit_path = arg + strlen("--junit=");
        else if (starts_with(arg, "--json="))        opts.test_json_path = arg + strlen("--json=");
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
