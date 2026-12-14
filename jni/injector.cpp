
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

    // Ensure dirs exist
    sprintf(cmd, "/system/bin/mkdir -p /data/data/%s/cache", package);
    system(cmd);
    sprintf(cmd, "/system/bin/mkdir -p /data/data/%s/files", package);
    system(cmd);

    char path[256];
    sprintf(path, "/data/data/%s/cache/libaudiofx.so", package);

    struct stat st;
    char data_dir[256];
    sprintf(data_dir, "/data/data/%s", package);
    if (stat(data_dir, &st) == 0) {
        sprintf(cmd, "/system/bin/cp %s %s", local_tmp, path);
        system(cmd);
        sprintf(cmd, "/system/bin/chmod 777 %s", path);
        system(cmd);
        sprintf(cmd, "/system/bin/chown %d:%d %s", st.st_uid, st.st_gid, path);
        system(cmd);
        sprintf(cmd, "/system/bin/chcon u:object_r:app_data_file:s0 %s", path);
        system(cmd);
        printf("[+] Dropped .so to %s\n", path);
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
    
    if (!remote_dlopen) {
        printf("[-] Failed to find remote dlopen\n");
        ptrace(PTRACE_DETACH, pid, 0, 0);
        return;
    }

    // 16-byte stack alignment (fixes SIGSEGV)
    uintptr_t stack = regs.sp & ~0xF;
    char *remote_path = (char *)(stack - 512);
    size_t len = strlen(lib_path) + 1;
    for (int i = 0; i < len; i += 8) {
        long val = 0;
        size_t chunk = (len - i) > 8 ? 8 : (len - i);
        memcpy(&val, lib_path + i, chunk);
        ptrace(PTRACE_POKEDATA, pid, remote_path + i, (void*)val);
    }

    uint32_t brk_insn = 0xd4200000; // BRK #0
    ptrace(PTRACE_POKEDATA, pid, (void*)((uintptr_t)remote_path - 128), (void*)brk_insn);

    regs.regs[0] = (uintptr_t)remote_path;
    regs.regs[1] = RTLD_NOW;
    regs.regs[30] = (uintptr_t)remote_path - 128;
    regs.pc = remote_dlopen;
    regs.sp = (uintptr_t)remote_path - 256;

    ptrace(PTRACE_SETREGSET, pid, (void*)NT_PRSTATUS, &iov);
    ptrace(PTRACE_CONT, pid, 0, 0);
    waitpid(pid, &status, 0);
    
    if (WIFSTOPPED(status)) {
        int sig = WSTOPSIG(status);
        if (sig == SIGTRAP) {
            printf("[+] Successfully returned from dlopen! Cheat Loaded.\n");
        } else if (sig == SIGSEGV) {
            printf("[-] dlopen caused SIGSEGV (crash in .so constructor).\n");
        } else {
            printf("[?] Stopped with signal: %d\n", sig);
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
        printf("[-] Game not running. Start the game first!\n");
        return 1;
    }
    printf("[+] Found game PID: %d\n", pid);
    
    drop_so(argv[1]);
    
    char target_lib[256];
    sprintf(target_lib, "/data/data/%s/cache/libaudiofx.so", argv[1]);

    inject_so(pid, target_lib);
    return 0;
}
