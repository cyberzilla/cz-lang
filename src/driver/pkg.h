#ifndef CZ_DRIVER_PKG_H
#define CZ_DRIVER_PKG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Pure-C11 FIPS 180-4 SHA-256 (zero external deps). */
void cz_sha256(const uint8_t *data, size_t len, uint8_t out_hash[32]);
void cz_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);

/* Subcommands: list, add <name> <path>, lock, verify */
int driver_pkg(int argc, const char *const *argv);

#endif /* CZ_DRIVER_PKG_H */
