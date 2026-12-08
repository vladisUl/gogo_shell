#define _GNU_SOURCE
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "llm.h"
#include <sys/stat.h>
#include <poll.h>
#include <fcntl.h>
#include <unistd.h>
#include <signal.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <stddef.h>
#include <time.h>
#include <limits.h>
#include <json-c/json.h>
#include <locale.h>
#include <readline/readline.h>

#define MODEL_NAME "dale-0.8b-1.0.0-Q4_K_M.gguf"
#define LIMIT 16384
static const char system_prompt[] =
 "Turn the request into one bash command for the Linux system described in the first line of the user message.\n"
 "Reply with only JSON {\"type\":\"command|refuse|unsure\",\"command\":\"...\",\"explanation\":\"...\"}: \"command\" is \"\" unless type is command; \"explanation\" is one short sentence in the language of the request.";
/* Keep Dale's trained JSON contract even in the interactive generation mode. */
static const char command_prompt[] =
 "Generate one Bash command for the Linux system described in the first line of the user message. The user will review and may edit the command before running it.\n"
 "Reply with only JSON {\"type\":\"command|refuse|unsure\",\"command\":\"...\",\"explanation\":\"...\"}. For a clear request return type command, one single-line command and an empty explanation. If no command can be determined use unsure with an empty command and a short explanation.";
static struct llm *engine;
static volatile sig_atomic_t stopping;
static void on_signal(int sig) { (void)sig; stopping=1; }
static int send_all(int fd,const char *s) {
    size_t n=strlen(s);
    while(n) { ssize_t k=write(fd,s,n); if(k<0 && errno==EINTR && !stopping) continue; if(k<=0)return -1; s+=k;n-=(size_t)k; }
    return 0;
}
static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (long long)t.tv_sec*1000+t.tv_nsec/1000000; }
/* Read one complete line, with a total deadline. No stdio read-ahead. */
static int line_read(int fd,char *s,size_t cap,int seconds) {
    long long end=now_ms()+1000LL*seconds; size_t n=0;
    for(;;) {
        long long rem=end-now_ms(); if(rem<=0||stopping) return -1;
        struct pollfd p={.fd=fd,.events=POLLIN}; int r=poll(&p,1,(int)rem);
        if(r<0&&errno==EINTR)continue;
        if(r<=0)return -1;
        char c; ssize_t k=read(fd,&c,1); if(k<0&&errno==EINTR)continue;
        if(k<=0 || c==0)return -1;
        if(c=='\n'){s[n]=0;return 0;}
        if(n+1>=cap)return -1;
        s[n++]=c;
    }
}
static char *trim(char *p) {
    while(isspace((unsigned char)*p))p++;
    size_t n=strlen(p); while(n&&isspace((unsigned char)p[n-1]))p[--n]=0;
    return p;
}
static socklen_t address(struct sockaddr_un *a) {
    memset(a,0,sizeof *a); a->sun_family=AF_UNIX;
    int n=snprintf(a->sun_path+1,sizeof a->sun_path-1,"gogo.dale.%lu",(unsigned long)geteuid());
    return (socklen_t)(offsetof(struct sockaddr_un,sun_path)+1+n);
}
static int same_user(int fd) {
    struct ucred u; socklen_t n=sizeof u;
    return getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&u,&n)==0 && u.uid==geteuid();
}
static int connect_daemon(void) {
    struct sockaddr_un a; socklen_t n=address(&a);
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    if(connect(fd,(struct sockaddr*)&a,n)<0||!same_user(fd)){close(fd);return -1;}
    return fd;
}
static int have_tool(const char *tool) {
    const char *path=getenv("PATH"); if(!path)return 0;
    char *buf=strdup(path); if(!buf)return 0;
    char *p=buf,*dir; int found=0;
    while((dir=strsep(&p,":"))!=NULL){char file[4096]; int n=snprintf(file,sizeof file,"%s/%s",*dir?dir:".",tool); if(n>0&&n<(int)sizeof file&&access(file,X_OK)==0){struct stat st;if(stat(file,&st)==0&&S_ISREG(st.st_mode)){found=1;break;}}}
    free(buf); return found;
}
static void os_value(char *dst,size_t cap,const char *s) {
    size_t i=0; if(*s=='"'||*s=='\'')s++;
    while(*s && (isalnum((unsigned char)*s)||strchr("._-",*s)) && i+1<cap)dst[i++]=(char)tolower((unsigned char)*s++);
    dst[i]=0;
}
static void context(char *out,size_t cap) {
    char id[128]="unknown",ver[128]="",line[512],tools[2048]="";
    FILE *f=fopen("/etc/os-release","r");
    if(f){while(fgets(line,sizeof line,f)){if(!strncmp(line,"ID=",3))os_value(id,sizeof id,line+3);else if(!strncmp(line,"VERSION_ID=",11))os_value(ver,sizeof ver,line+11);}fclose(f);}
    const char *list[]={"7z","apk","apt","bat","batcat","convert","curl","dig","dnf","doas","docker","exiftool","eza","fd","fdfind","ffmpeg","firewall-cmd","flatpak","fzf","gcc","getfacl","git","hostnamectl","htop","ip","iptables","journalctl","jq","kubectl","loginctl","lsof","magick","make","nc","ncdu","netstat","nft","nmcli","nmap","pacman","pdftotext","podman","python3","rg","rsync","setfacl","snap","ss","ssh","sudo","systemctl","timedatectl","tree","ufw","unrar","unzip","wget","xz","yq","yum","zip","zstd","zypper"};
    const char *pm="none",*pms[]={"apt","dnf","yum","pacman","zypper","apk"};
    for(size_t i=0;i<sizeof pms/sizeof *pms;i++)if(have_tool(pms[i])){pm=pms[i];break;}
    for(size_t i=0;i<sizeof list/sizeof *list;i++)if(have_tool(list[i])){if(*tools)strcat(tools,",");strcat(tools,list[i]);}
    snprintf(out,cap,"os=linux distro=%s%s%s pm=%s tools=%s",*id?id:"unknown",*ver?"-":"",ver,pm,*tools?tools:"none");
}
static bool abort_inference(void *opaque) {
    (void)opaque;
    return stopping != 0;
}

/* /proc/self/exe resolves the launcher symlink, so installation is relocatable. */
static int install_root(char *root,size_t cap) {
    ssize_t n=readlink("/proc/self/exe",root,cap-1);
    if(n<0||(size_t)n>=cap-1)return -1;
    root[n]=0;
    char *p=strrchr(root,'/');
    if(!p)return -1;
    *p=0;
    p=strrchr(root,'/');
    if(!p)return -1;
    *p=0;
    return 0;
}
static int join_path(char *out,size_t cap,const char *root,const char *suffix) {
    int n=snprintf(out,cap,"%s/%s",root,suffix);
    return n<0||(size_t)n>=cap?-1:0;
}
static int launch_model(void) {
    char root[PATH_MAX],lib[PATH_MAX],model[PATH_MAX];
    if(install_root(root,sizeof root)||
       join_path(lib,sizeof lib,root,"lib")||
       join_path(model,sizeof model,root,"models/" MODEL_NAME))return -1;
    const char *override=getenv("GOGO_MODEL");
    const char *path=override&&*override?override:model;
    if(access(path,R_OK)){fprintf(stderr,"Model not readable: %s\n",path);return -1;}
    long n=sysconf(_SC_NPROCESSORS_ONLN);
    int threads=n>0&&n<8?(int)n:8;
    engine=llm_load(path,lib,threads,2048,abort_inference,NULL);
    return engine?0:-1;
}
static void stop_model(void) {
    llm_unload(engine);
    engine=NULL;
}
static int infer(const char *request,char *reply,size_t cap,int interactive) {
    char ctx[4096],prompt[8192];
    context(ctx,sizeof ctx);
    int n=snprintf(prompt,sizeof prompt,
        "<|im_start|>system\n%s<|im_end|>\n"
        "<|im_start|>user\n%s\n%s<|im_end|>\n"
        "<|im_start|>assistant\n<think>\n\n</think>\n\n",
        interactive?command_prompt:system_prompt,ctx,request);
    if(n<0||(size_t)n>=sizeof prompt)return 1;
    return llm_generate(engine,prompt,200,reply,cap);
}
static void daemon_loop(int listener,int ready) {
    if(setsid()<0)_exit(1);
    struct sigaction sa={.sa_handler=on_signal};sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM,&sa,NULL);sigaction(SIGINT,&sa,NULL);
    int null=open("/dev/null",O_RDWR|O_CLOEXEC);
    if(null<0)_exit(1);
    dup2(null,0);dup2(null,1);dup2(null,2);close(null);
    char root[PATH_MAX],logpath[PATH_MAX];
    if(!install_root(root,sizeof root)&&!join_path(logpath,sizeof logpath,root,"gogo.log")){
        int log=open(logpath,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW|O_CLOEXEC,0600);
        if(log>=0){dup2(log,2);close(log);}
    }
    if(launch_model()){stop_model();send_all(ready,"ERROR\n");close(ready);_exit(1);}
    if(send_all(ready,"OK\n")){close(ready);stop_model();_exit(1);}close(ready);
    int stop_client=-1;
    while(!stopping){
        struct pollfd p={.fd=listener,.events=POLLIN};int r=poll(&p,1,1000);
        if(r<0){if(errno==EINTR)continue;break;}
        if(r==0)continue;
        int fd=accept4(listener,NULL,NULL,SOCK_CLOEXEC);if(fd<0)continue;
        char request[1024],reply[LIMIT]="";
        if(!same_user(fd)||line_read(fd,request,sizeof request,5)){close(fd);continue;}
        if(!strcmp(request,"STOP")){stop_client=fd;break;}
        if(!strcmp(request,"STATUS")){send_all(fd,"OK\n");close(fd);continue;}
        int interactive=!strncmp(request,"GEN ",4);
        if((!interactive&&strncmp(request,"ASK ",4))||!request[4]){send_all(fd,"ERR invalid request\n");close(fd);continue;}
        int rc=infer(request+4,reply,sizeof reply,interactive);
        if(rc<0){send_all(fd,"ERR backend failed\n");close(fd);if(stopping)break;continue;}
        if(rc>0)send_all(fd,"ERR invalid response\n");
        else {send_all(fd,"OK\n");send_all(fd,reply);}
        close(fd);
    }
    stop_model();close(listener);
    if(stop_client>=0){send_all(stop_client,"OK\n");close(stop_client);}
    _exit(0);
}
static int start(void) {
    struct sockaddr_un a;socklen_t n=address(&a);
    int s=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);if(s<0){perror("socket");return 1;}
    if(bind(s,(struct sockaddr*)&a,n)<0){if(errno==EADDRINUSE)fprintf(stderr,"Gogo already started or starting\n");else perror("bind");close(s);return 1;}
    if(listen(s,8)){perror("listen");close(s);return 1;}
    int p[2];if(pipe2(p,O_CLOEXEC)){close(s);return 1;}
    struct sigaction sa={.sa_handler=on_signal};sigemptyset(&sa.sa_mask);
    sigaction(SIGINT,&sa,NULL);sigaction(SIGTERM,&sa,NULL);
    pid_t pid=fork();if(pid==0){close(p[0]);daemon_loop(s,p[1]);}
    close(s);close(p[1]);if(pid<0){close(p[0]);return 1;}
    puts("Loading Dale...");fflush(stdout);
    char reply[64];int rc=line_read(p[0],reply,sizeof reply,140);close(p[0]);
    if(rc||strcmp(reply,"OK")){
        kill(pid,SIGTERM);
        while(waitpid(pid,NULL,0)<0&&errno==EINTR){}
        fprintf(stderr,"Gogo start failed (see gogo.log in the installation directory)\n");return 1;
    }
    puts("Gogo started (native libllama)");return 0;
}
static const char *getstr(struct json_object *o,const char *key) {
    struct json_object *v;if(!json_object_object_get_ex(o,key,&v)||!json_object_is_type(v,json_type_string))return NULL;
    const char *s=json_object_get_string(v);return strlen(s)==(size_t)json_object_get_string_len(v)?s:NULL;
}
/* UX heuristic, not a Bash parser or a security filter.
 * A state-changing builtin needs the caller's shell, not bash -c.
 * Recognize literal command words at common command boundaries. */
static int parent_shell_command(const char *p) {
    static const char *const builtins[]={
        "cd","pushd","popd","dirs","export","source",".","alias","unalias",
        "unset","set","shopt","umask","ulimit","read","readarray","mapfile",
        "declare","typeset","local","readonly","trap","enable","hash",
        "history","fc","jobs","fg","bg","wait","disown","bind","getopts",
        "shift","let","exit","logout","exec","return","eval","function"
    };
    static const char *const prefixes[]={
        "builtin","command","--","-p","!","time","if","then","else","elif",
        "while","until","do"
    };
    int expect=1;
    while(*p){
        if(isspace((unsigned char)*p)){p++;continue;}
        if(*p=='#')break;
        if(strchr(";&|(){}",*p)){expect=1;p++;continue;}
        if(strchr("<>",*p)){if(expect)return 1;p++;continue;}
        char word[128];size_t n=0;int quote=0,dynamic=0,large=0;
        while(*p){
            unsigned char c=(unsigned char)*p;
            if(!quote&&(isspace(c)||strchr(";&|(){}<>",c)))break;
            p++;
            if(c=='\\'&&quote!='\''){
                if(!*p)return 1;
                c=(unsigned char)*p++;
            }else if(c=='\''||c=='"'){
                if(!quote){quote=c;continue;}
                if(quote==c){quote=0;continue;}
            }else if(quote!='\''&&(c=='
    struct json_tokener *t=json_tokener_new();if(!t)return 1;
    json_tokener_set_flags(t,JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *o=json_tokener_parse_ex(t,reply,(int)strlen(reply));
    int ok=json_tokener_get_error(t)==json_tokener_success;
    size_t end=json_tokener_get_parse_end(t);json_tokener_free(t);
    if(!ok||!o||*trim(reply+end)||!json_object_is_type(o,json_type_object)||json_object_object_length(o)!=3){if(o)json_object_put(o);fprintf(stderr,"Invalid JSON; nothing executed\n");return 2;}
    const char *type=getstr(o,"type"),*cmd=getstr(o,"command"),*exp=getstr(o,"explanation");
    if(!type||!cmd||!exp){json_object_put(o);fprintf(stderr,"Invalid fields\n");return 2;}
    if((!strcmp(type,"refuse")||!strcmp(type,"unsure"))&&!*cmd){fprintf(stderr,"Dale: %s\n",exp);json_object_put(o);return 3;}
    if(strcmp(type,"command")||!*cmd||strpbrk(cmd,"\r\n")){json_object_put(o);fprintf(stderr,"Invalid command\n");return 2;}
    if(interactive){int rc=edit_command(cmd);json_object_put(o);return rc;}
    if(isatty(STDOUT_FILENO)&&!getenv("NO_COLOR"))
        printf("\033[1;33mShell command: %s\033[0m\n",cmd);
    else printf("Shell command: %s\n",cmd);
    fflush(stdout);
    if(dry){json_object_put(o);return 0;}
    signal(SIGPIPE,SIG_DFL);
    execl("/bin/bash","bash","-c",cmd,(char*)NULL);
    perror("bash");json_object_put(o);return 127;
}
int main(int argc,char **argv) {
    signal(SIGPIPE,SIG_IGN);
    if(argc<2||(argc==2&&(!strcmp(argv[1],"--help")||!strcmp(argv[1],"-h")))){
        puts("Usage: gogo start | stop | status | [--dry-run | -c] <request>\n"
             "  start, stop, status  Manage the resident model\n"
             "  <request>           Generate and execute immediately\n"
             "  --dry-run <request> Generate and display without execution\n"
             "  -c <request>        Edit generated command; Enter runs, Ctrl+C cancels\n"
             "                      Parent-shell commands are displayed for copying\n"
             "  -h, --help          Display this help\n"
             "  --version           Display version");
        return argc<2?2:0;
    }
    if(argc==2&&!strcmp(argv[1],"--version")){puts("GOGO 0.3.0 (native libllama b12810)");return 0;}
    if(argc==2&&!strcmp(argv[1],"start"))return start();
    int dry=argc>1&&!strcmp(argv[1],"--dry-run");
    int interactive=argc>1&&!strcmp(argv[1],"-c");
    if((dry||interactive)&&argc==2){fprintf(stderr,"Missing request\n");return 2;}
    if(interactive&&(!isatty(STDIN_FILENO)||!isatty(STDOUT_FILENO))){
        fprintf(stderr,"-c requires an interactive terminal; use --dry-run instead\n");return 2;
    }
    int stop=argc==2&&!strcmp(argv[1],"stop"),status=argc==2&&!strcmp(argv[1],"status");
    int fd=connect_daemon();if(fd<0){fprintf(stderr,"Gogo is stopped. Run gogo start.\n");return 1;}
    char msg[1024]="ASK ",reply[LIMIT]="",line[LIMIT];size_t used=4;
    if(interactive)memcpy(msg,"GEN ",4);
    if(stop||status)strcpy(msg,stop?"STOP\n":"STATUS\n");
    else {
        int space=0;
        for(int i=(dry||interactive)?2:1;i<argc;i++){if(used>4)space=1;for(const unsigned char *p=(unsigned char*)argv[i];*p;p++){
            if(isspace(*p)){space=1;continue;}
            if(used+(space&&used>4?1:0)+1>1004){close(fd);fprintf(stderr,"Request exceeds 1000 bytes\n");return 2;}
            if(space&&used>4)msg[used++]=' ';
            space=0;msg[used++]=(char)*p;
        }}
        if(used==4){close(fd);return 2;}msg[used++]='\n';msg[used]=0;
    }
    if(send_all(fd,msg)||line_read(fd,line,sizeof line,150)){close(fd);fprintf(stderr,"Gogo connection failed\n");return 1;}
    if(strcmp(line,"OK")){fprintf(stderr,"%s\n",line);close(fd);return 1;}
    if(stop||status){close(fd);puts(stop?"Gogo stopped":"Gogo running");return 0;}
    size_t n=0;for(;;){ssize_t k=read(fd,reply+n,sizeof reply-1-n);if(k<0&&errno==EINTR)continue;if(k<0){close(fd);return 1;}if(!k)break;n+=(size_t)k;if(n>=sizeof reply-1){close(fd);return 2;}}
    close(fd);reply[n]=0;if(strlen(reply)!=n)return 2;return run_reply(reply,dry,interactive);
}
||c=='\x60'))dynamic=1;
            if(n+1<sizeof word)word[n++]=(char)c;else large=1;
        }
        if(quote)return 1;
        word[n]=0;
        if(!expect)continue;
        /* Leading assignments and computed command names are copy-only. */
        if(dynamic||large||!n||strchr(word,'='))return 1;
        for(size_t i=0;i<sizeof builtins/sizeof *builtins;i++)
            if(!strcmp(word,builtins[i]))return 1;
        int prefix=0;
        for(size_t i=0;i<sizeof prefixes/sizeof *prefixes;i++)
            if(!strcmp(word,prefixes[i])){prefix=1;break;}
        if(!prefix)expect=0;
    }
    return 0;
}
static int editable_text(const char *s) {
    /* Never put raw terminal control bytes or multiline commands into Readline. */
    for(const unsigned char *p=(const unsigned char *)s;*p;p++)
        if(*p<32||*p==127)return 0;
    return 1;
}
static const char *initial_command;
static int prefill_readline(void) {
    rl_insert_text(initial_command);
    rl_point=rl_end;
    return 0;
}
static int edit_command(const char *cmd) {
    if(!editable_text(cmd)){fprintf(stderr,"Invalid command text\n");return 2;}
    setlocale(LC_CTYPE,"");
    initial_command=cmd;
    rl_startup_hook=prefill_readline;
    char *edited=readline("> ");
    rl_startup_hook=NULL;
    initial_command=NULL;
    if(!edited)return 0;
    char *p=trim(edited);
    if(!*p){free(edited);return 0;}
    if(!editable_text(p)){fprintf(stderr,"Invalid command text\n");free(edited);return 2;}
    if(parent_shell_command(p)){
        printf("Copy this command into your shell:\n%s\n",p);
        free(edited);return 0;
    }
    fflush(stdout);
    signal(SIGPIPE,SIG_DFL);
    execl("/bin/bash","bash","-c",p,(char*)NULL);
    perror("bash");free(edited);return 127;
}
static int run_reply(char *reply,int dry,int interactive) {
    struct json_tokener *t=json_tokener_new();if(!t)return 1;
    json_tokener_set_flags(t,JSON_TOKENER_STRICT|JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *o=json_tokener_parse_ex(t,reply,(int)strlen(reply));
    int ok=json_tokener_get_error(t)==json_tokener_success;
    size_t end=json_tokener_get_parse_end(t);json_tokener_free(t);
    if(!ok||!o||*trim(reply+end)||!json_object_is_type(o,json_type_object)||json_object_object_length(o)!=3){if(o)json_object_put(o);fprintf(stderr,"Invalid JSON; nothing executed\n");return 2;}
    const char *type=getstr(o,"type"),*cmd=getstr(o,"command"),*exp=getstr(o,"explanation");
    if(!type||!cmd||!exp){json_object_put(o);fprintf(stderr,"Invalid fields\n");return 2;}
    if((!strcmp(type,"refuse")||!strcmp(type,"unsure"))&&!*cmd){fprintf(stderr,"Dale: %s\n",exp);json_object_put(o);return 3;}
    if(strcmp(type,"command")||!*cmd||strpbrk(cmd,"\r\n")){json_object_put(o);fprintf(stderr,"Invalid command\n");return 2;}
    if(isatty(STDOUT_FILENO)&&!getenv("NO_COLOR"))
        printf("\033[1;33mShell command: %s\033[0m\n",cmd);
    else printf("Shell command: %s\n",cmd);
    fflush(stdout);
    if(dry){json_object_put(o);return 0;}
    signal(SIGPIPE,SIG_DFL);
    execl("/bin/bash","bash","-c",cmd,(char*)NULL);
    perror("bash");json_object_put(o);return 127;
}
int main(int argc,char **argv) {
    signal(SIGPIPE,SIG_IGN);
    if(argc<2||(argc==2&&(!strcmp(argv[1],"--help")||!strcmp(argv[1],"-h")))){
        puts("Usage: gogo start | stop | status | [--dry-run] <request>");
        return argc<2?2:0;
    }
    if(argc==2&&!strcmp(argv[1],"--version")){puts("GOGO 0.2.0 (native libllama b12810)");return 0;}
    if(argc==2&&!strcmp(argv[1],"start"))return start();
    int dry=argc>1&&!strcmp(argv[1],"--dry-run");
    if(dry&&argc==2){fprintf(stderr,"Missing request\n");return 2;}
    int stop=argc==2&&!strcmp(argv[1],"stop"),status=argc==2&&!strcmp(argv[1],"status");
    int fd=connect_daemon();if(fd<0){fprintf(stderr,"Gogo is stopped. Run gogo start.\n");return 1;}
    char msg[1024]="ASK ",reply[LIMIT]="",line[LIMIT];size_t used=4;
    if(stop||status)strcpy(msg,stop?"STOP\n":"STATUS\n");
    else {
        int space=0;
        for(int i=dry?2:1;i<argc;i++){if(used>4)space=1;for(const unsigned char *p=(unsigned char*)argv[i];*p;p++){
            if(isspace(*p)){space=1;continue;}
            if(used+(space&&used>4?1:0)+1>1004){close(fd);fprintf(stderr,"Request exceeds 1000 bytes\n");return 2;}
            if(space&&used>4)msg[used++]=' ';
            space=0;msg[used++]=(char)*p;
        }}
        if(used==4){close(fd);return 2;}msg[used++]='\n';msg[used]=0;
    }
    if(send_all(fd,msg)||line_read(fd,line,sizeof line,150)){close(fd);fprintf(stderr,"Gogo connection failed\n");return 1;}
    if(strcmp(line,"OK")){fprintf(stderr,"%s\n",line);close(fd);return 1;}
    if(stop||status){close(fd);puts(stop?"Gogo stopped":"Gogo running");return 0;}
    size_t n=0;for(;;){ssize_t k=read(fd,reply+n,sizeof reply-1-n);if(k<0&&errno==EINTR)continue;if(k<0){close(fd);return 1;}if(!k)break;n+=(size_t)k;if(n>=sizeof reply-1){close(fd);return 2;}}
    close(fd);reply[n]=0;if(strlen(reply)!=n)return 2;return run_reply(reply,dry);
}
