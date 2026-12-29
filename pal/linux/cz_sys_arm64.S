// pal/linux/cz_sys_arm64.S — Zero-libc Linux AArch64 syscall shim (AAPCS64)
// Compiled directly by `zig cc -target aarch64-linux-musl -nostdlib` when targeting linux-arm64.
.text

.globl cz_linux_read
cz_linux_read:
    // (x0 = fd, x1 = buf, x2 = len) -> x0 = bytes read
    mov x8, #63         // SYS_read
    svc #0
    ret

.globl cz_linux_write
cz_linux_write:
    // (x0 = fd, x1 = buf, x2 = len) -> x0 = bytes written
    mov x8, #64         // SYS_write
    svc #0
    ret

.globl cz_linux_open
cz_linux_open:
    // (x0 = path, x1 = flags, x2 = mode) -> x0 = fd (via SYS_openat AT_FDCWD=-100)
    mov x3, x2          // mode -> x3
    mov x2, x1          // flags -> x2
    mov x1, x0          // path -> x1
    mov x0, #-100       // AT_FDCWD
    mov x8, #56         // SYS_openat
    svc #0
    ret

.globl cz_linux_close
cz_linux_close:
    // (x0 = fd) -> x0 = 0 on success
    mov x8, #57         // SYS_close
    svc #0
    ret

.globl cz_linux_mmap
cz_linux_mmap:
    // (x0 = addr, x1 = len, x2 = prot, x3 = flags, x4 = fd, x5 = off) -> x0 = addr
    mov x8, #222        // SYS_mmap
    svc #0
    ret

.globl cz_linux_munmap
cz_linux_munmap:
    // (x0 = addr, x1 = len) -> x0 = 0 on success
    mov x8, #215        // SYS_munmap
    svc #0
    ret

.globl cz_linux_socket
cz_linux_socket:
    // (x0 = domain, x1 = type, x2 = protocol) -> x0 = fd
    mov x8, #198        // SYS_socket
    svc #0
    ret

.globl cz_linux_connect
cz_linux_connect:
    // (x0 = fd, x1 = sockaddr*, x2 = addrlen) -> x0 = 0 on success
    mov x8, #203        // SYS_connect
    svc #0
    ret

.globl cz_linux_bind
cz_linux_bind:
    mov x8, #200        // SYS_bind
    svc #0
    ret

.globl cz_linux_listen
cz_linux_listen:
    mov x8, #201        // SYS_listen
    svc #0
    ret

.globl cz_linux_accept
cz_linux_accept:
    mov x8, #202        // SYS_accept
    svc #0
    ret

.globl cz_linux_setsockopt
cz_linux_setsockopt:
    // (x0 = fd, x1 = level, x2 = optname, x3 = optval*, x4 = optlen) -> x0 = 0 on success
    mov x8, #208        // SYS_setsockopt
    svc #0
    ret

.globl cz_linux_sendto
cz_linux_sendto:
    mov x8, #206        // SYS_sendto
    svc #0
    ret

.globl cz_linux_recvfrom
cz_linux_recvfrom:
    mov x8, #207        // SYS_recvfrom
    svc #0
    ret

.globl cz_linux_clock_gettime
cz_linux_clock_gettime:
    mov x8, #113        // SYS_clock_gettime
    svc #0
    ret

.globl cz_linux_nanosleep
cz_linux_nanosleep:
    mov x8, #101        // SYS_nanosleep
    svc #0
    ret

.globl cz_linux_poll
cz_linux_poll:
    // (x0 = pollfd*, x1 = nfds, w2 = timeout_ms) -> x0 = ready count via SYS_ppoll (73)
    sub sp, sp, #16
    sxtw x9, w2
    mov x10, #1000
    sdiv x11, x9, x10
    msub x12, x11, x10, x9
    movz x13, #0x4240
    movk x13, #0x000F, lsl #16   // 1_000_000
    mul x12, x12, x13
    stp x11, x12, [sp]
    mov x2, sp
    mov x3, xzr
    mov x4, #8
    mov x8, #73         // SYS_ppoll
    svc #0
    add sp, sp, #16
    ret

.globl cz_linux_unlink
cz_linux_unlink:
    mov x1, x0
    mov x2, xzr
    mov x0, #-100       // AT_FDCWD
    mov x8, #35         // SYS_unlinkat
    svc #0
    ret

.globl cz_linux_mkdir
cz_linux_mkdir:
    mov x2, x1
    mov x1, x0
    mov x0, #-100       // AT_FDCWD
    mov x8, #34         // SYS_mkdirat
    svc #0
    ret

.globl cz_linux_lseek
cz_linux_lseek:
    mov x8, #62         // SYS_lseek
    svc #0
    ret

.globl cz_linux_ioctl
cz_linux_ioctl:
    mov x8, #29         // SYS_ioctl
    svc #0
    ret

.globl cz_linux_exit
cz_linux_exit:
    // (x0 = code) -> noreturn
    mov x8, #93         // SYS_exit
    svc #0
    brk #0
