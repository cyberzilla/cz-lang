#ifndef CZ_DRIVER_BUILD_H
#define CZ_DRIVER_BUILD_H

#include "../backend/backend.h"

#include <stdbool.h>

typedef enum CliCommand {
    CMD_BUILD = 0,
    CMD_RUN,
    CMD_EMIT_ASM,
    CMD_TEST,
    CMD_INIT,
    CMD_PREVIEW,
    CMD_DESIGN,
    CMD_LSP,
    CMD_PKG,
    CMD_HELP,
    CMD_VERSION
} CliCommand;

typedef enum AsmToolChoice {
    ASM_TOOL_AUTO = 0,
    ASM_TOOL_NASM,
    ASM_TOOL_ML64,
    ASM_TOOL_DIRECT
} AsmToolChoice;

typedef enum LinuxUiMode {
    LINUX_UI_WIRE = 0,
    LINUX_UI_CAIRO = 1,
    LINUX_UI_AUTO = 2
} LinuxUiMode;

typedef struct BuildOptions {
    CliCommand cmd;
    const char *input_path;
    const char *out_path;
    const char *target;
    bool target_explicit;
    AsmToolChoice asm_tool;
    SubsystemKind subsystem;
    bool mode_explicit;
    LinuxUiMode ui_mode;
    int opt_level; /* 0 = none, 1 = constant folding + DCE (default) */
    bool opt_explicit;
    bool aslr;
    bool borrow_check;
    bool safe_mode;
    bool headless_test;
    bool no_rsrc;
    bool rsrc_explicit;
    bool debug_info;
    bool strip_symbols;
    bool bindgen;
    const char *app_name;
    const char *app_version;
    const char *app_company;
    const char *icon_path;
    const char *exports_filter;
    const char *test_filter;
    const char *test_junit_path;
    const char *test_json_path;
} BuildOptions;

int driver_execute(const BuildOptions *opts);

#endif /* CZ_DRIVER_BUILD_H */
