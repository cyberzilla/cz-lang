#ifndef CZ_DRIVER_TOOLS_EXTRA_H
#define CZ_DRIVER_TOOLS_EXTRA_H

/* Subcommands implemented in src/driver/tools_extra.c (Fase 4C, 6B & embedded Android host). */
int driver_doc(int argc, const char *const *argv);
int driver_bench(int argc, const char *const *argv);
int driver_bindgen_c(int argc, const char *const *argv);
int driver_emit_android_host(int argc, const char *const *argv);

#endif /* CZ_DRIVER_TOOLS_EXTRA_H */
