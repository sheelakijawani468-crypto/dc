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

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "DC_INJECT", __VA_ARGS__)

extern const unsigned char _binary_libaudiofx_so_start[];
extern const unsigned char _binary_libaudiofx_so_end[];

void drop_so() {
    FILE *f = fopen("/data/local/tmp/DontCrycheats/libaudiofx.so", "wb");
    if (!f) return;
    fwrite(_binary_libaudiofx_so_start, 1, _binary_libaudiofx_so_end - _binary_libaudiofx_so_start, f);
    fclose(f);
    chmod("/data/local/tmp/DontCrycheats/libaudiofx.so", 0777);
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

void inject_so(int pid, const char* lib_path) {
    struct ptrace_io_desc desc;
    struct user_pt_regs regs;
    struct iovec iov = { &regs, sizeof(regs) };
    int status;

    if (ptrace(PTRACE_ATTACH, pid, 0, 0) < 0) { LOGI("Attach failed."); return; }
    waitpid(pid, &status, 0);

    ptrace(PTRACE_GETREGSET, pid, (void*)NT_PRSTATUS, &iov);
    struct user_pt_regs backup = regs;

    void *local_dlopen = (void*)dlopen;
    
    char map_path[64], line[512];
    sprintf(map_path, "/proc/%d/maps", pid);
    FILE *f = fopen(map_path, "r");
    if (!f) return;
    
    uintptr_t remote_libc_base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "libc.so")) {
            unsigned long start;
            if (sscanf(line, "%lx-", &start) == 1) {
                remote_libc_base = start;
                break;
            }
        }
    }
    fclose(f);

    char *remote_path = (char *)(regs.sp - 256);
    for (int i = 0; i < strlen(lib_path); i += 8) {
        long val = 0;
        memcpy(&val, lib_path + i, (strlen(lib_path) - i) > 8 ? 8 : (strlen(lib_path) - i));
        ptrace(PTRACE_POKEDATA, pid, remote_path + i, (void*)val);
    }
    ptrace(PTRACE_POKEDATA, pid, remote_path + strlen(lib_path), 0);

    regs.regs[0] = (uintptr_t)remote_path;
    regs.regs[1] = RTLD_NOW;
    regs.pc = (uintptr_t)local_dlopen;
    regs.sp = (uintptr_t)remote_path - 128; 

    ptrace(PTRACE_SETREGSET, pid, (void*)NT_PRSTATUS, &iov);
    ptrace(PTRACE_CONT, pid, 0, 0);
    waitpid(pid, &status, 0);

    ptrace(PTRACE_SETREGSET, pid, (void*)NT_PRSTATUS, &iov);
    ptrace(PTRACE_DETACH, pid, 0, 0);
    LOGI("Injection sequence finished.");
}

int main(int argc, char** argv) {
    if (argc < 2) {
        printf("Usage: %s <package_name>\n", argv[0]);
        return 1;
    }
    mkdir("/data/local/tmp/DontCrycheats", 0777);
    drop_so();
    int pid = get_pid(argv[1]);
    if (pid == -1) {
        printf("Game not running. Start the game first!\n");
        return 1;
    }
    LOGI("Found game PID: %d", pid);
    inject_so(pid, "/data/local/tmp/DontCrycheats/libaudiofx.so");
    printf("Done.\n");
    return 0;
}
