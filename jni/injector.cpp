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
#include <errno.h>

extern "C" {
    extern const unsigned char _binary_libaudiofx_so_start[];
    extern const unsigned char _binary_libaudiofx_so_end[];
}

void drop_so(const char* package) {
    const char *local_tmp = "/data/local/tmp/libaudiofx.so";
    FILE *f = fopen(local_tmp, "wb");
    if (!f) { printf("[-] Cannot write to /data/local/tmp\n"); return; }
    fwrite(_binary_libaudiofx_so_start, 1, _binary_libaudiofx_so_end - _binary_libaudiofx_so_start, f);
    fclose(f);
    
    char cmd[512];
    sprintf(cmd, "/system/bin/chmod 777 %s", local_tmp); system(cmd);
    sprintf(cmd, "/system/bin/mkdir -p /data/data/%s/cache", package); system(cmd);

    char path[256], data_dir[256];
    sprintf(path, "/data/data/%s/cache/libaudiofx.so", package);
    sprintf(data_dir, "/data/data/%s", package);
    struct stat st;
    if (stat(data_dir, &st) == 0) {
        sprintf(cmd, "/system/bin/cp %s %s", local_tmp, path); system(cmd);
        sprintf(cmd, "/system/bin/chmod 444 %s", path); system(cmd);
        sprintf(cmd, "/system/bin/chown %d:%d %s", st.st_uid, st.st_gid, path); system(cmd);
        sprintf(cmd, "/system/bin/chcon u:object_r:apk_data_file:s0 %s", path); system(cmd);
        
        char aim[256], esp[256], conf[256];
        sprintf(aim, "/data/data/%s/cache/aim_on", package);
        sprintf(esp, "/data/data/%s/cache/esp_on", package);
        sprintf(conf, "/data/data/%s/cache/offsets.conf", package);
        FILE *fa = fopen(aim, "wb"); if (fa) fclose(fa);
        FILE *fe = fopen(esp, "wb"); if (fe) fclose(fe);
        FILE *fc = fopen(conf, "w");
        if (fc) { fprintf(fc, "AIM_FOV=180.0\nAIM_SMOOTH=0.22\nAIM_MAX_DIST=400.0\nAIM_RANDOM_DEG=0.25\n"); fclose(fc); }
        sprintf(cmd, "/system/bin/chmod 444 %s %s %s", aim, esp, conf); system(cmd);
        sprintf(cmd, "/system/bin/chown %d:%d %s %s %s", st.st_uid, st.st_gid, aim, esp, conf); system(cmd);
        sprintf(cmd, "/system/bin/chcon u:object_r:apk_data_file:s0 %s %s %s", aim, esp, conf); system(cmd);
        printf("[+] Dropped .so + flags to %s\n", path);
    } else {
        printf("[-] App data dir not found\n");
    }
}

int get_pid(const char* package) {
    char cmd[256];
    sprintf(cmd, "pidof %s", package);
    FILE *fp = popen(cmd, "r");
    if (!fp) return -1;
    int pid = -1; fscanf(fp, "%d", &pid); pclose(fp);
    return pid;
}

uintptr_t get_remote_func_addr(int pid, const char* lib_name, const char* func_name) {
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512]; uintptr_t local_base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, lib_name)) { sscanf(line, "%lx-", &local_base); break; }
    }
    fclose(f);
    if (!local_base) return 0;
    void* handle = dlopen(lib_name, RTLD_NOW);
    if (!handle) return 0;
    void* local_addr = dlsym(handle, func_name);
    if (!local_addr) return 0;
    uintptr_t offset = (uintptr_t)local_addr - local_base;

    char rp[256]; sprintf(rp, "/proc/%d/maps", pid);
    f = fopen(rp, "r");
    if (!f) return 0;
    uintptr_t remote_base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, lib_name)) { sscanf(line, "%lx-", &remote_base); break; }
    }
    fclose(f);
    if (!remote_base) return 0;
    return remote_base + offset;
}

uintptr_t get_remote_brk_addr(int pid) {
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return 0;
    char line[512]; uintptr_t local_base = 0, rx_start = 0, rx_end = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "libc.so")) {
            if (!local_base) sscanf(line, "%lx-", &local_base);
            if (strstr(line, "r-xp")) { sscanf(line, "%lx-%lx", &rx_start, &rx_end); break; }
        }
    }
    fclose(f);
    if (!local_base || !rx_start || !rx_end) return 0;

    uintptr_t brk_offset = 0;
    for (uintptr_t addr = rx_start; addr + 4 <= rx_end; addr += 4) {
        uint32_t insn = *(uint32_t*)addr;
        if ((insn & 0xFFE0001F) == 0xD4200000) { brk_offset = addr - local_base; break; }
    }
    if (!brk_offset) return 0;

    char mp[64]; sprintf(mp, "/proc/%d/maps", pid);
    f = fopen(mp, "r");
    if (!f) return 0;
    uintptr_t remote_base = 0;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, "libc.so")) { sscanf(line, "%lx-", &remote_base); break; }
    }
    fclose(f);
    if (!remote_base) return 0;
    return remote_base + brk_offset;
}

int get_tids(int pid, int* tids, int max_count) {
    char path[64]; sprintf(path, "/proc/%d/task", pid);
    DIR* d = opendir(path);
    if (!d) return 0;
    int count = 0;
    struct dirent* entry;
    while ((entry = readdir(d)) && count < max_count) {
        if (entry->d_name[0] == '.') continue;
        int tid = atoi(entry->d_name);
        if (tid > 0) tids[count++] = tid;
    }
    closedir(d);
    return count;
}

bool is_sleeping_thread(int pid, int tid) {
    char path[64]; sprintf(path, "/proc/%d/task/%d/wchan", pid, tid);
    FILE* f = fopen(path, "r");
    if (!f) return false;
    char buf[128] = {0}; fgets(buf, sizeof(buf), f); fclose(f);
    if (strstr(buf, "futex") || strstr(buf, "epoll") || strstr(buf, "poll") ||
        strstr(buf, "pselect") || strstr(buf, "nanosleep") || strstr(buf, "sigwait")) return true;
    return false;
}

int hijack_and_dlopen(int tid, const char* lib_path, uintptr_t remote_dlopen, uintptr_t brk_addr) {
    int status;
    if (ptrace(PTRACE_ATTACH, tid, 0, 0) < 0) return -1;
    if (waitpid(tid, &status, 0) < 0) { ptrace(PTRACE_DETACH, tid, 0, 0); return -1; }
    if (!WIFSTOPPED(status)) { ptrace(PTRACE_DETACH, tid, 0, 0); return -1; }

    struct user_pt_regs regs;
    struct iovec iov = { &regs, sizeof(regs) };
    if (ptrace(PTRACE_GETREGSET, tid, (void*)NT_PRSTATUS, &iov) < 0) {
        ptrace(PTRACE_DETACH, tid, 0, 0); return -1;
    }
    struct user_pt_regs backup = regs;
    struct iovec backup_iov = { &backup, sizeof(backup) };

    uintptr_t stack = regs.sp & ~0xF;
    uintptr_t remote_path = stack - 1024;

    unsigned char saved_stack[512];
    for (int i = 0; i < 512; i += 8) {
        errno = 0;
        long v = ptrace(PTRACE_PEEKDATA, tid, (void*)(remote_path + i), 0);
        if (v == -1 && errno) { ptrace(PTRACE_DETACH, tid, 0, 0); return -1; }
        memcpy(&saved_stack[i], &v, 8);
    }

    size_t len = strlen(lib_path) + 1;
    for (size_t i = 0; i < len; i += 8) {
        long val = 0;
        size_t chunk = (len - i) > 8 ? 8 : (len - i);
        memcpy(&val, lib_path + i, chunk);
        if (ptrace(PTRACE_POKEDATA, tid, (void*)(remote_path + i), (void*)val) < 0) {
            ptrace(PTRACE_DETACH, tid, 0, 0); return -1;
        }
    }

    regs.regs[0] = remote_path;
    regs.regs[1] = RTLD_NOW;
    regs.regs[30] = brk_addr;
    regs.pc = remote_dlopen;
    regs.sp = stack - 2048;

    if (ptrace(PTRACE_SETREGSET, tid, (void*)NT_PRSTATUS, &iov) < 0) {
        ptrace(PTRACE_DETACH, tid, 0, 0); return -1;
    }

    ptrace(PTRACE_CONT, tid, 0, 0);

    int result = -2;
    for (int waited = 0; waited < 15000; waited += 20) {
        pid_t r = waitpid(tid, &status, WNOHANG);
        if (r > 0) {
            if (WIFSTOPPED(status)) {
                int sig = WSTOPSIG(status);
                if (sig == SIGTRAP) {
                    ptrace(PTRACE_GETREGSET, tid, (void*)NT_PRSTATUS, &iov);
                    result = (regs.regs[0] != 0) ? 1 : 0;
                } else if (sig == SIGSEGV) result = -3;
                else result = -1;
            } else if (WIFEXITED(status) || WIFSIGNALED(status)) result = -3;
            break;
        } else if (r == 0) usleep(20000);
        else break;
    }

    if (result == -2) {
        printf("[-] Tid %d: dlopen timed out (stuck in linker)\n", tid);
        ptrace(PTRACE_DETACH, tid, 0, 0);
        return -2;
    }

    for (int i = 0; i < 512; i += 8) {
        long v; memcpy(&v, &saved_stack[i], 8);
        ptrace(PTRACE_POKEDATA, tid, (void*)(remote_path + i), (void*)v);
    }
    ptrace(PTRACE_SETREGSET, tid, (void*)NT_PRSTATUS, &backup_iov);
    ptrace(PTRACE_DETACH, tid, 0, 0);
    return result;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 2) { printf("Usage: %s <package>\n", argv[0]); return 1; }

    int pid = get_pid(argv[1]);
    if (pid == -1) { printf("[-] Game not running\n"); return 1; }
    printf("[+] Game PID: %d\n", pid);

    drop_so(argv[1]);

    char target_lib[256];
    sprintf(target_lib, "/data/data/%s/cache/libaudiofx.so", argv[1]);

    uintptr_t remote_dlopen = get_remote_func_addr(pid, "libdl.so", "dlopen");
    if (!remote_dlopen) remote_dlopen = get_remote_func_addr(pid, "libc.so", "dlopen");
    uintptr_t brk_addr = get_remote_brk_addr(pid);

    if (!remote_dlopen || !brk_addr) {
        printf("[-] Resolution failed: dlopen=%lx brk=%lx\n",
               (unsigned long)remote_dlopen, (unsigned long)brk_addr);
        return 1;
    }
    printf("[+] dlopen=0x%lx brk=0x%lx\n",
           (unsigned long)remote_dlopen, (unsigned long)brk_addr);

    int tids[512];
    int n = get_tids(pid, tids, 512);
    if (n == 0) { tids[0] = pid; n = 1; }
    printf("[+] Found %d threads\n", n);

    int succeeded = 0;
    for (int i = 0; i < n && !succeeded; i++) {
        if (!is_sleeping_thread(pid, tids[i])) continue;
        printf("[*] Trying sleeping tid %d...\n", tids[i]);
        int r = hijack_and_dlopen(tids[i], target_lib, remote_dlopen, brk_addr);
        if (r == 1) { printf("[+] SUCCESS via tid %d\n", tids[i]); succeeded = 1; }
        else if (r == 0) { printf("[-] dlopen returned NULL via tid %d (SELinux?)\n", tids[i]); }
        else if (r == -2) { printf("[-] Timeout tid %d, next\n", tids[i]); }
        else if (r == -3) { printf("[-] CRASH via tid %d — game died\n", tids[i]); break; }
    }

    if (!succeeded) {
        printf("[*] Trying main tid %d...\n", pid);
        int r = hijack_and_dlopen(pid, target_lib, remote_dlopen, brk_addr);
        if (r == 1) { printf("[+] SUCCESS via main tid\n"); succeeded = 1; }
        else if (r == 0) printf("[-] dlopen returned NULL via main tid (SELinux)\n");
    }

    if (succeeded) printf("[+] DONE — cheat loaded\n");
    else printf("[-] All methods failed\n");
    return 0;
}
