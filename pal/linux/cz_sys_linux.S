# pal/linux/cz_sys_linux.S — Zero-libc Linux x86-64 syscall shim (SysV AMD64 ABI)
# Compiled directly by `zig cc -target x86_64-linux-musl -nostdlib` when targeting linux-x64.
.intel_syntax noprefix
.text

.globl cz_linux_read
cz_linux_read:
    # (rdi = fd, rsi = buf, rdx = len) -> rax = bytes read
    xor eax, eax        # SYS_read (0)
    syscall
    ret

.globl cz_linux_write
cz_linux_write:
    # (rdi = fd, rsi = buf, rdx = len) -> rax = bytes written
    mov eax, 1          # SYS_write (1)
    syscall
    ret

.globl cz_linux_open
cz_linux_open:
    # (rdi = path, rsi = flags, rdx = mode) -> rax = fd (via SYS_openat AT_FDCWD=-100)
    mov r10, rdx        # mode -> r10
    mov rdx, rsi        # flags -> rdx
    mov rsi, rdi        # path -> rsi
    mov rdi, -100       # AT_FDCWD
    mov eax, 257        # SYS_openat (257)
    syscall
    ret

.globl cz_linux_close
cz_linux_close:
    # (rdi = fd) -> rax = 0 on success
    mov eax, 3          # SYS_close (3)
    syscall
    ret

.globl cz_linux_mmap
cz_linux_mmap:
    # (rdi = addr, rsi = len, rdx = prot, rcx = flags, r8 = fd, r9 = off) -> rax = addr
    mov r10, rcx        # Linux syscall ABI uses r10 instead of rcx
    mov eax, 9          # SYS_mmap (9)
    syscall
    ret

.globl cz_linux_munmap
cz_linux_munmap:
    # (rdi = addr, rsi = len) -> rax = 0 on success
    mov eax, 11         # SYS_munmap (11)
    syscall
    ret

.globl cz_linux_socket
cz_linux_socket:
    # (rdi = domain, rsi = type, rdx = protocol) -> rax = fd
    mov eax, 41         # SYS_socket (41)
    syscall
    ret

.globl cz_linux_connect
cz_linux_connect:
    # (rdi = fd, rsi = sockaddr*, rdx = addrlen) -> rax = 0 on success
    mov eax, 42         # SYS_connect (42)
    syscall
    ret

.globl cz_linux_bind
cz_linux_bind:
    # (rdi = fd, rsi = sockaddr*, rdx = addrlen) -> rax = 0 on success
    mov eax, 49         # SYS_bind (49)
    syscall
    ret

.globl cz_linux_listen
cz_linux_listen:
    # (rdi = fd, rsi = backlog) -> rax = 0 on success
    mov eax, 50         # SYS_listen (50)
    syscall
    ret

.globl cz_linux_accept
cz_linux_accept:
    # (rdi = fd, rsi = sockaddr*, rdx = addrlen*) -> rax = client fd
    mov eax, 43         # SYS_accept (43)
    syscall
    ret

.globl cz_linux_setsockopt
cz_linux_setsockopt:
    # (rdi = fd, rsi = level, rdx = optname, rcx = optval*, r8 = optlen) -> rax = 0 on success
    mov r10, rcx
    mov eax, 54         # SYS_setsockopt (54)
    syscall
    ret

.globl cz_linux_sendto
cz_linux_sendto:
    # (rdi=fd, rsi=buf, rdx=len, rcx=flags, r8=addr, r9=addrlen)
    mov r10, rcx
    mov eax, 44         # SYS_sendto (44)
    syscall
    ret

.globl cz_linux_recvfrom
cz_linux_recvfrom:
    # (rdi=fd, rsi=buf, rdx=len, rcx=flags, r8=addr, r9=addrlen*)
    mov r10, rcx
    mov eax, 45         # SYS_recvfrom (45)
    syscall
    ret

.globl cz_linux_clock_gettime
cz_linux_clock_gettime:
    # (rdi = clk_id, rsi = timespec*) -> rax = 0 on success
    mov eax, 228        # SYS_clock_gettime (228)
    syscall
    ret

.globl cz_linux_nanosleep
cz_linux_nanosleep:
    # (rdi = req*, rsi = rem*) -> rax = 0 on success
    mov eax, 35         # SYS_nanosleep (35)
    syscall
    ret

.globl cz_linux_poll
cz_linux_poll:
    # (rdi = pollfd*, rsi = nfds, rdx = timeout_ms) -> rax = ready count
    mov eax, 7          # SYS_poll (7)
    syscall
    ret

.globl cz_linux_unlink
cz_linux_unlink:
    # (rdi = path) -> rax = 0 on success
    mov eax, 87         # SYS_unlink (87)
    syscall
    ret

.globl cz_linux_mkdir
cz_linux_mkdir:
    # (rdi = path, rsi = mode) -> rax = 0 on success
    mov eax, 83         # SYS_mkdir (83)
    syscall
    ret

.globl cz_linux_lseek
cz_linux_lseek:
    # (rdi = fd, rsi = off, rdx = whence) -> rax = offset
    mov eax, 8          # SYS_lseek (8)
    syscall
    ret

.globl cz_linux_ioctl
cz_linux_ioctl:
    # (rdi = fd, rsi = request, rdx = arg) -> rax = result
    mov eax, 16         # SYS_ioctl (16)
    syscall
    ret

.globl cz_linux_exit
cz_linux_exit:
    # (rdi = code) -> noreturn
    mov eax, 60         # SYS_exit (60)
    syscall
    ud2
