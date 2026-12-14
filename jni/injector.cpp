#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/ptrace.h>
#include <sys/wait.h>
#include <sys/user.h>
#include <sys/uio.h>
#include <asm/ptrace.h>
#include <sys/mman.h>
#include <dirent.h>
#include <dlfcn.h>
#include <android/log.h>
#include <elf.h>
#include <sys/stat.h>
#include <signal.h>

extern "C" {
    extern const unsigned char _binary_libaudiofx_so_start[];
    extern const unsigned char _binary_libaudiofx_so_end[];
}

uintptr_t find_brk_in_lib(int pid, const char* target_lib) {
    char map_path[64];
    sprintf(map_path, "/proc/%d/maps", pid);
    FILE *f = fopen(map_path, "r");
    if (!f) return 0;
    char line[512];
    uintptr_t start = 0, end = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, target_lib) && strstr(line, "r-xp")) {
            sscanf(line, "%lx-%lx", &start, &end);
            break;
        }
    }
    fclose(f);
    if (!start || !end) return 0;

    char mem_path[64];
    sprintf(mem_path, "/proc/%d/mem", pid);
    int mem_fd = open(mem_path, O_RDONLY);
    if (mem_fd < 0) return 0;

    uint8_t buf[65536];
    uintptr_t addr = start;
    while (addr < end) {
        size_t to_read = (end - addr) > sizeof(buf) ? sizeof(buf) : (end - addr);
        if (pread(mem_fd, buf, to_read, addr) != (ssize_t)to_read) break;
        for (size_t i = 0; i + 4 <= to_read; i += 4) {
            uint32_t insn;
            memcpy(&insn, buf + i, 4);
            if ((insn & 0xFFE0001F) == 0xD4200000) { // BRK #imm
                close(mem_fd);
                printf("[+] Found BRK at %lx in %s\n", addr + i, target_lib);
                return addr + i;
            }
        }
        addr += to_read;
    }
    close(mem_fd);
    return 0;
}

void drop_so(const char* package) {
    const char *local_tmp = "/data/local/tmp/libaudiofx.so";
    FILE *f = fopen(local_tmp, "wb");
    if (!f) {
        printf("[-] Failed to write to /data/local/tmp\n");
        return;
    }
    fwrite(_binary_libaudiofx_so_start, 1, _binary_libaudiofx_so_end - _binary_libaudiofx_so_start, f);
    fclose(f);
    
    char cmd[512];
    sprintf(cmd, "/system/bin/chmod 777 %s", local_tmp);
    system(cmd);

    sprintf(cmd, "/system/bin/mkdir -p /data/data/%s/cache", package);
    system(cmd);

    char path[256];
    sprintf(path, "/data/data/%s/cache/libaudiofx.so", package);

    struct stat st;
    char data_dir[256];
    sprintf(data_dir, "/data/data/%s", package);
    if (stat(data_dir, &st) == 0) {
        sprintf(cmd, "/system/bin/cp %s %s", local_tmp, path);
        system(cmd);
        sprintf(cmd, "/system/bin/chmod 444 %s", path);
        system(cmd);
        sprintf(cmd, "/system/bin/chown %d:%d %s", st.st_uid, st.st_gid, path);
        system(cmd);
        sprintf(cmd, "/system/bin/chcon u:object_r:apk_data_file:s0 %s", path);
        system(cmd);
        
        // Create default flag files in cache so game can read them
        char aim_path[256], esp_path[256];
        sprintf(aim_path, "/data/data/%s/cache/aim_on", package);
        sprintf(esp_path, "/data/data/%s/cache/esp_on", package);
        FILE *fa = fopen(aim_path, "wb"); if (fa) fclose(fa);
        FILE *fe = fopen(esp_path, "wb"); if (fe) fclose(fe);
        sprintf(cmd, "/system/bin/chmod 444 %s %s", aim_path, esp_path);
        system(cmd);
        sprintf(cmd, "/system/bin/chown %d:%d %s %s", st.st_uid, st.st_gid, aim_path, esp_path);
        system(cmd);
        sprintf(cmd, "/system/bin/chcon u:object_r:apk_data_file:s0 %s %s", aim_path, esp_path);
        system(cmd);

        printf("[+] Dropped .so and flags to %s\n", path);
    } else {
        printf("[-] Failed to find app data dir\n");
    }
}

int get_pid(const char* package) {
    char cmd[256];
    sprintf(cmd, "pidof %s", package);
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    int pid = -1;
    fscanf(fp, "%d", &pid);
    pclose(fp);
    return pid;
}

uintptr_t get_remote_func_addr(int pid, const char* lib_name, const char* func_name) {
    char local_path[256] = "/proc/self/maps";
    FILE *f = fopen(local_path, "r");
    if (!f) return 0;
    char line[512];
    uintptr_t local_base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, lib_name)) {
            sscanf(line, "%lx-", &local_base);
            break;
        }
    }
    fclose(f);
    if (!local_base) return 0;

    void* handle = dlopen(lib_name, RTLD_NOW);
    if (!handle) return 0;
    void* local_addr = dlsym(handle, func_name);
    if (!local_addr) return 0;
    
    uintptr_t offset = (uintptr_t)local_addr - local_base;

    char remote_path[256];
    sprintf(remote_path, "/proc/%d/maps", pid);
    f = fopen(remote_path, "r");
    if (!f) return 0;
    uintptr_t remote_base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, lib_name)) {
            sscanf(line, "%lx-", &remote_base);
            break;
        }
    }
    fclose(f);
    if (!remote_base) return 0;

    return remote_base + offset;
}

void inject_so(int pid, const char* lib_path) {
    struct user_pt_regs regs;
    struct iovec iov = { &regs, sizeof(regs) };
    int status;

    if (ptrace(PTRACE_ATTACH, pid, 0, 0) < 0) { printf("[-] Attach failed.\n"); return; }
    waitpid(pid, &status, 0);

    ptrace(PTRACE_GETREGSET, pid, (void*)NT_PRSTATUS, &iov);
    struct user_pt_regs backup = regs;
    struct iovec backup_iov = { &backup, sizeof(backup) };

    uintptr_t remote_dlopen = get_remote_func_addr(pid, "libdl.so", "dlopen");
    if (!remote_dlopen) remote_dlopen = get_remote_func_addr(pid, "libc.so", "dlopen");
    
    uintptr_t brk_addr = find_brk_in_lib(pid, "libunity.so");
    if (!brk_addr) brk_addr = find_brk_in_lib(pid, "libil2cpp.so");
    if (!brk_addr) brk_addr = find_brk_in_lib(pid, "libc.so");

    if (!remote_dlopen || !brk_addr) {
        printf("[-] Failed to resolve dlopen or BRK addr\n");
        ptrace(PTRACE_DETACH, pid, 0, 0);
        return;
    }

    uintptr_t stack = regs.sp & ~0xF;
    char *remote_path = (char *)(stack - 1024);
    size_t len = strlen(lib_path) + 1;
    for (size_t i = 0; i < len; i += 8) {
        long val = 0;
        size_t chunk = (len - i) > 8 ? 8 : (len - i);
        memcpy(&val, lib_path + i, chunk);
        ptrace(PTRACE_POKEDATA, pid, remote_path + i, (void*)val);
    }

    regs.regs[0] = (uintptr_t)remote_path;
    regs.regs[1] = RTLD_NOW;
    regs.regs[30] = brk_addr; // Safe executable app-namespace trap
    regs.pc = remote_dlopen;
    regs.sp = stack - 2048;

    ptrace(PTRACE_SETREGSET, pid, (void*)NT_PRSTATUS, &iov);
    ptrace(PTRACE_CONT, pid, 0, 0);
    waitpid(pid, &status, 0);
    
    if (WIFSTOPPED(status)) {
        int sig = WSTOPSIG(status);
        if (sig == SIGTRAP) {
            ptrace(PTRACE_GETREGSET, pid, (void*)NT_PRSTATUS, &iov);
            if (regs.regs[0] != 0) {
                printf("[+] dlopen SUCCESS! Handle: 0x%lx\n", regs.regs[0]);
            } else {
                printf("[-] dlopen returned NULL (blocked by SELinux/W^X)\n");
            }
        } else {
            printf("[-] Stopped with unexpected signal: %d\n", sig);
        }
    }

    ptrace(PTRACE_SETREGSET, pid, (void*)NT_PRSTATUS, &backup_iov);
    ptrace(PTRACE_DETACH, pid, 0, 0);
    printf("[+] Injection finished.\n");
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("Usage: %s <package_name>\n", argv[0]);
        return 1;
    }
    
    int pid = get_pid(argv[1]);
    if (pid == -1) {
        printf("[-] Game not running.\n");
        return 1;
    }
    printf("[+] Found game PID: %d\n", pid);
    
    drop_so(argv[1]);
    
    char target_lib[256];
    sprintf(target_lib, "/data/data/%s/cache/libaudiofx.so", argv[1]);

    inject_so(pid, target_lib);
    return 0;
}
