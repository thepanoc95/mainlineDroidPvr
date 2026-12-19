/*
 * pvr-init.c - tiny init/service manager shim for chroots.
 *
 * Provides minimal OpenRC-compatible behavior that programs commonly check:
 *  - /run/openrc/softlevel
 *  - /run/openrc/sysinit etc.
 *  - rc-status / rc-service / openrc command shims (via argv[0] or subcommand)
 *  - simple service start/stop/status for a small set of services
 *
 * It is NOT a full OpenRC replacement. It is meant for mainline-distro chroots
 * where no real init is running.
 *
 * Build (chroot, glibc/musl):  cc -O2 -Wall -Wextra -o pvr-init pvr-init.c
 * Build (android/termux):      clang --target=aarch64-linux-android36 -O2 -Wall -Wextra -o pvr-init pvr-init.c
 *
 * Usage:
 *   pvr-init daemon            # run supervisor (foreground)
 *   pvr-init start <name>      # start a service
 *   pvr-init stop <name>       # stop a service
 *   pvr-init status <name>     # status
 *   pvr-init rc-status [--servicelist]
 *   pvr-init rc-service <name> start|stop|status|restart
 *   pvr-init openrc [runlevel] # mark runlevel started
 *
 * SPDX-License-Identifier: MIT
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef PVR_INIT_RUN_DIR
#define PVR_INIT_RUN_DIR "/run/pvr-init"
#endif
#ifndef OPENRC_RUN_DIR
#define OPENRC_RUN_DIR "/run/openrc"
#endif
#ifndef SERVICE_DIR
#define SERVICE_DIR "/etc/pvr-init.d"
#endif

static void logmsg(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt);
    fprintf(stderr, "[pvr-init] "); vfprintf(stderr, fmt, ap); fprintf(stderr, "\n");
    va_end(ap);
}

static int ensure_dir(const char *path, mode_t mode) {
    if (mkdir(path, mode) == 0) return 0;
    if (errno == EEXIST) return 0;
    return -1;
}
static int ensure_dirs(void) {
    ensure_dir("/run", 0755);
    ensure_dir(OPENRC_RUN_DIR, 0755);
    ensure_dir(PVR_INIT_RUN_DIR, 0755);
    ensure_dir(PVR_INIT_RUN_DIR "/svcs", 0755);
    return 0;
}
static void write_file(const char *path, const char *s) {
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(s, f); fclose(f);
}
static int read_pidfile(const char *name) {
    char p[512]; snprintf(p,sizeof(p), PVR_INIT_RUN_DIR "/svcs/%s.pid", name);
    FILE *f=fopen(p,"r"); if(!f) return -1;
    int pid=-1; if (fscanf(f,"%d",&pid) != 1) pid = -1; fclose(f); return pid;
}
static void write_pidfile(const char *name, pid_t pid) {
    char p[512]; snprintf(p,sizeof(p), PVR_INIT_RUN_DIR "/svcs/%s.pid", name);
    char buf[64]; snprintf(buf,sizeof(buf),"%d\n",(int)pid); write_file(p,buf);
}
static int pid_alive(pid_t pid) {
    if (pid <= 0) return 0;
    if (kill(pid, 0) == 0) return 1;
    return errno == EPERM;
}

static const char *service_cmd(const char *name) {
    /* Built-in known services. Can be extended via /etc/pvr-init.d/<name>.cmd */
    static char buf[1024];
    char path[512]; snprintf(path,sizeof(path), SERVICE_DIR "/%s.cmd", name);
    FILE *f=fopen(path,"r");
    if (f) { if(fgets(buf,sizeof(buf),f)){ size_t n=strlen(buf); while(n && (buf[n-1]=='\n'||buf[n-1]=='\r')) buf[--n]=0; fclose(f); return buf; } fclose(f); }
    if (strcmp(name,"dbus")==0) return "dbus-daemon --system --nofork --nopidfile";
    if (strcmp(name,"seatd")==0) return "seatd -g video";
    if (strcmp(name,"udev")==0 || strcmp(name,"systemd-udevd")==0) return "/usr/lib/systemd/systemd-udevd --daemon";
    if (strcmp(name,"pvr-bridge")==0) return "pvr-bridge-client-keepalive"; /* placeholder */
    return NULL;
}

static int svc_start(const char *name) {
    ensure_dirs();
    int pid = read_pidfile(name);
    if (pid_alive(pid)) { printf(" * %s: already started (pid %d)\n", name, pid); return 0; }
    const char *cmd = service_cmd(name);
    if (!cmd) { printf(" * %s: no command defined (create %s/%s.cmd)\n", name, SERVICE_DIR, name); return 1; }
    pid_t p = fork();
    if (p < 0) { perror("fork"); return 1; }
    if (p == 0) {
        setsid();
        /* child: exec via shell */
        execl("/bin/sh","sh","-c",cmd,(char*)NULL);
        execl("/system/bin/sh","sh","-c",cmd,(char*)NULL);
        _exit(127);
    }
    write_pidfile(name, p);
    printf(" * Starting %s ... [ok] (pid %d)\n", name, (int)p);
    return 0;
}
static int svc_stop(const char *name) {
    int pid = read_pidfile(name);
    if (!pid_alive(pid)) { printf(" * %s: not running\n", name); return 0; }
    kill(pid, SIGTERM);
    for(int i=0;i<20;i++){ if(!pid_alive(pid)) break; usleep(100*1000); }
    if (pid_alive(pid)) kill(pid, SIGKILL);
    char p[512]; snprintf(p,sizeof(p), PVR_INIT_RUN_DIR "/svcs/%s.pid", name); unlink(p);
    printf(" * Stopping %s ... [ok]\n", name);
    return 0;
}
static int svc_status(const char *name) {
    int pid = read_pidfile(name);
    if (pid_alive(pid)) { printf(" * status: started (pid %d)\n", pid); return 0; }
    printf(" * status: stopped\n"); return 3;
}

static int cmd_rc_status(int argc, char **argv) {
    ensure_dirs();
    int list = 0;
    for(int i=0;i<argc;i++) if(strcmp(argv[i],"--servicelist")==0 || strcmp(argv[i],"-s")==0) list=1;
    printf("Runlevel: default\n");
    const char *known[] = {"dbus","seatd","udev","pvr-bridge",NULL};
    for(int i=0; known[i]; i++){
        int pid = read_pidfile(known[i]);
        const char *st = pid_alive(pid) ? "started" : "stopped";
        if (list) printf(" %s\n", known[i]);
        else printf(" %-20s [ %s ]\n", known[i], st);
    }
    /* also list pidfiles */
    DIR *d = opendir(PVR_INIT_RUN_DIR "/svcs");
    if (d) {
        struct dirent *de;
        while((de=readdir(d))){
            if(strstr(de->d_name,".pid")){
                char name[256]; snprintf(name,sizeof(name),"%s",de->d_name);
                char *dot=strrchr(name,'.'); if(dot) *dot=0;
                int knownp=0; for(int i=0;known[i];i++) if(strcmp(known[i],name)==0) knownp=1;
                if(knownp) continue;
                int pid=read_pidfile(name);
                if(list) printf(" %s\n", name);
                else printf(" %-20s [ %s ]\n", name, pid_alive(pid)?"started":"stopped");
            }
        }
        closedir(d);
    }
    return 0;
}

static int cmd_openrc(const char *runlevel) {
    ensure_dirs();
    if (!runlevel || !*runlevel) runlevel = "default";
    write_file(OPENRC_RUN_DIR "/softlevel", runlevel);
    char p[256]; snprintf(p,sizeof(p), OPENRC_RUN_DIR "/%s", runlevel);
    ensure_dir(p,0755);
    /* common files some tools look for */
    char initpid[256]; snprintf(initpid,sizeof(initpid),"%d\n", (int)getpid());
    write_file(OPENRC_RUN_DIR "/init.pid", initpid);
    write_file(OPENRC_RUN_DIR "/rc.conf", "# pvr-init shim\n");
    /* mark sysinit/boot/default as started */
    ensure_dir(OPENRC_RUN_DIR "/sysinit", 0755);
    ensure_dir(OPENRC_RUN_DIR "/boot", 0755);
    ensure_dir(OPENRC_RUN_DIR "/default", 0755);
    ensure_dir(OPENRC_RUN_DIR "/started", 0755);
    printf(" * Caching service dependencies ... [ok]\n");
    printf(" * Runlevel '%s' marked as started (pvr-init shim)\n", runlevel);
    return 0;
}

static int cmd_daemon(void) {
    ensure_dirs();
    cmd_openrc("default");
    logmsg("supervisor running (pid %d). Creating OpenRC shim state.", (int)getpid());
    logmsg("Run services with: pvr-init start <name>");
    /* reap children */
    signal(SIGCHLD, SIG_DFL);
    for(;;) {
        int st; pid_t p = waitpid(-1, &st, 0);
        if (p < 0) { if (errno==EINTR) continue; sleep(1); }
        (void)p; (void)st;
    }
    return 0;
}

static void usage(void) {
    fprintf(stderr,
        "pvr-init - minimal OpenRC/init shim for chroots\n"
        "Commands:\n"
        "  daemon                         Run supervisor / create openrc state\n"
        "  openrc [runlevel]              Mark runlevel started (default: default)\n"
        "  rc-status [--servicelist]      Show service status (OpenRC-like)\n"
        "  start|stop|status|restart <n>  Manage a service\n"
        "  rc-service <n> <action>        OpenRC-style service control\n"
        "  help\n");
}

int main(int argc, char **argv) {
    const char *prog = argv[0];
    const char *base = strrchr(prog,'/'); base = base?base+1:prog;

    /* behave by argv[0] name too */
    if (strcmp(base,"rc-status")==0) return cmd_rc_status(argc-1, argv+1);
    if (strcmp(base,"rc-service")==0) {
        if (argc < 3) { fprintf(stderr,"Usage: rc-service <name> <start|stop|status|restart>\n"); return 2; }
        const char *name=argv[1], *act=argv[2];
        if (strcmp(act,"start")==0) return svc_start(name);
        if (strcmp(act,"stop")==0) return svc_stop(name);
        if (strcmp(act,"status")==0) return svc_status(name);
        if (strcmp(act,"restart")==0){ svc_stop(name); return svc_start(name); }
        if (strcmp(act,"exists")==0) return service_cmd(name)?0:1;
        fprintf(stderr,"unknown action: %s\n", act); return 2;
    }
    if (strcmp(base,"openrc")==0) return cmd_openrc(argc>1?argv[1]:"default");

    if (argc < 2) { usage(); return 2; }
    const char *cmd = argv[1];
    if (strcmp(cmd,"daemon")==0 || strcmp(cmd,"init")==0) return cmd_daemon();
    if (strcmp(cmd,"openrc")==0) return cmd_openrc(argc>2?argv[2]:"default");
    if (strcmp(cmd,"rc-status")==0) return cmd_rc_status(argc-2, argv+2);
    if (strcmp(cmd,"start")==0 && argc>2) return svc_start(argv[2]);
    if (strcmp(cmd,"stop")==0 && argc>2) return svc_stop(argv[2]);
    if (strcmp(cmd,"status")==0 && argc>2) return svc_status(argv[2]);
    if (strcmp(cmd,"restart")==0 && argc>2) { svc_stop(argv[2]); return svc_start(argv[2]); }
    if (strcmp(cmd,"rc-service")==0 && argc>3) {
        const char *name=argv[2], *act=argv[3];
        if (strcmp(act,"start")==0) return svc_start(name);
        if (strcmp(act,"stop")==0) return svc_stop(name);
        if (strcmp(act,"status")==0) return svc_status(name);
        if (strcmp(act,"restart")==0){ svc_stop(name); return svc_start(name); }
    }
    if (strcmp(cmd,"help")==0||strcmp(cmd,"--help")==0){ usage(); return 0; }
    usage(); return 2;
}
