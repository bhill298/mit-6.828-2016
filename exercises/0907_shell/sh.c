#include <stdlib.h>
#include <unistd.h>
#include <stdio.h>
#include <fcntl.h>
#include <string.h>
#include <assert.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/stat.h>

// Simplifed xv6 shell.

#define MAXARGS 10
#define CMD_BUF_SIZE 512

// All commands have at least a type. Have looked at the type, the code
// typically casts the *cmd to some specific cmd type.
struct cmd {
    int type;                //  ' ' (exec), | (pipe), '<' or '>' for redirection
};

struct execcmd {
    int type;                // ' '
    char *argv[MAXARGS];     // arguments to the command to be exec-ed
};

struct redircmd {
    int type;                // < or > 
    struct cmd *cmd;         // the command to be run (e.g., an execcmd)
    char *file;              // the input/output file
    int mode;                // the mode to open the file with
    int fd;                  // the file descriptor number to use for the file
};

struct pipecmd {
    int type;                // |
    struct cmd *left;        // left side of pipe
    struct cmd *right;       // right side of pipe
};

// same as original functions but exit on failure.
int fork1(void);
int execvp1(const char*, char *const[]);
int close1(int);
int open1(const char*, int, mode_t);
int pipe1(int[2]);
int dup1(int);

struct cmd *parsecmd(char*);

// Execute cmd in child process context. Never returns.
void runcmd(struct cmd *cmd)
{
    struct execcmd *ecmd;
    struct pipecmd *pcmd;
    struct redircmd *rcmd;

    if(cmd == 0)
        exit(0);
    
    switch(cmd->type) {
        case ' ':
            ecmd = (struct execcmd*)cmd;
            if(ecmd->argv[0] == 0)
                exit(0);
            execvp1(ecmd->argv[0], ecmd->argv);
            break;
        case '>':
        case '<':
            rcmd = (struct redircmd*)cmd;
            close1(rcmd->fd);
            open1(rcmd->file, rcmd->mode, S_IRUSR|S_IWUSR|S_IRGRP|S_IWGRP|S_IROTH);
            runcmd(rcmd->cmd);
            break;
        case '|':
            pcmd = (struct pipecmd*)cmd;
            int pipefd[2];
            // pipefd[0] is read pipefd[1] is write
            pipe1(pipefd);
            int pid = fork1();
            if (pid == 0) {
                // write end from stdout
                close1(STDOUT_FILENO);
                dup1(pipefd[1]);
                close1(pipefd[0]);
                close1(pipefd[1]);
                runcmd(pcmd->left);
            }
            else {
                // read end into stdin
                close1(STDIN_FILENO);
                dup1(pipefd[0]);
                close1(pipefd[0]);
                close1(pipefd[1]);
                runcmd(pcmd->right);
            }
            break;
        default:
            fprintf(stderr, "unknown runcmd\n");
            exit(-1);
    }        
    exit(0);
}

int getcmd(char *buf, int nbuf)
{
    if (isatty(fileno(stdin)))
        fprintf(stdout, "$ ");
    memset(buf, 0, nbuf);
    char * fgets_err = fgets(buf, nbuf, stdin);
    if(fgets_err == NULL) // EOF or read error
        return -1;
    return 0;
}

int is_whitespace(char);

char *tilde_substitution(char *cmd)
{
    // the result is heap allocated and so will have to be freed when it is no
    // longer needed
    // returns NULL if no substitutions made, or an error occurs
    char *home = getenv("HOME");
    if (home == NULL) {
        return NULL;
    }
    size_t home_len = strlen(home);
    char *new_cmd = malloc(CMD_BUF_SIZE);
    if (new_cmd == NULL) {
        return NULL;
    }
    char *new_cmd_p = new_cmd;
    size_t max_size = CMD_BUF_SIZE;
    size_t current_size = 0;
    // substitute the first character
    int whitespace_flag = 1;
    int substitution_made = 0;
    char *copy_src;
    size_t copy_size;
    while (*cmd != '\0') {
        // only substitute if at the start or if the previous char was whitespace
        if (whitespace_flag && *cmd == '~') {
            substitution_made = 1;
            copy_src = home;
            copy_size = home_len;
        }
        else {
            copy_src = cmd;
            copy_size = 1;
        }
        // check if the current size + the new size still has enough room with
        // a null terminator added at the end
        if (copy_size + current_size + 1 > max_size) {
            max_size = max_size * 2;
            char *new_cmd_realloc = realloc(new_cmd, max_size);
            if (new_cmd_realloc == NULL) {
                free(new_cmd);
                return NULL;
            }
            new_cmd = new_cmd_realloc;
            new_cmd_p = new_cmd + current_size;
        }
        memcpy(new_cmd_p, copy_src, copy_size);
        new_cmd_p += copy_size;
        current_size += copy_size;
        if (is_whitespace(*cmd)) {
            whitespace_flag = 1;
        }
        else {
            whitespace_flag = 0;
        }
        cmd++;
    }
    if (!substitution_made) {
        free(new_cmd);
        return NULL;
    }
    else {
        *new_cmd_p = '\0';
        return new_cmd;
    }
}

char *trim_whitespace(char*);
char *trim_trailing_whitespace(char*);

int main(void)
{
    static char buf[CMD_BUF_SIZE];
    int r;

    // Read and run input commands.
    while (getcmd(buf, sizeof(buf)) >= 0) {
        char *start = buf;
        char *next_start = NULL;
        do {
            start = trim_whitespace(start);
            // handle ';' and '&'
            char *cmd_delimiter = strpbrk(start, ";&");
            int should_background = 0;
            if (cmd_delimiter != NULL) {
                if (*cmd_delimiter == '&') {
                    should_background = 1;
                }
                next_start = cmd_delimiter;
                char *after = trim_whitespace(next_start + 1);
                if (*after == ';' || *after == '&') {
                    printf("Syntax error: unexpected token after %c", *next_start);
                    break;
                }
                *next_start = '\0';
                // this bounds check shouldn't be completely necessary
                next_start++;
            }
            else {
                next_start = NULL;
            }
            trim_trailing_whitespace(start);
            char *built_cmd = NULL;
            int cmd_needs_freeing = 1;
            built_cmd = tilde_substitution(start);
            if (built_cmd == NULL) {
                built_cmd = start;
                cmd_needs_freeing = 0;
            }
            size_t len = strlen(built_cmd);
            // Run commands that require special handling
            // Clumsy but will have to do for now.
            if (len >= 2 && built_cmd[0] == 'c' && built_cmd[1] == 'd' &&
                    (built_cmd[2] == '\0' || is_whitespace(built_cmd[2]))) {
                // handle cd command
                // Chdir has no effect on the parent if run in the child.
                // chop \n if present
                if (built_cmd[len-1] == '\n') {
                    built_cmd[len-1] = '\0';  
                }
                char *cd_target = built_cmd+2;
                // trim any whitespace, if any, between cd and its argument
                cd_target = trim_whitespace(cd_target);
                if (*cd_target == '\0') {
                    // special case for if we just have 'cd'
                    char *home = getenv("HOME");
                    if (home != NULL) {
                        cd_target = home;
                    }
                }
                if (chdir(cd_target) < 0)
                    fprintf(stderr, "cannot cd %s\n", cd_target);
            }
            else if (len >= 4 && built_cmd[0] == 'w' && built_cmd[1] == 'a' && built_cmd[2] == 'i' &&
                     built_cmd[3] == 't' && (built_cmd[4] == '\0' || is_whitespace(built_cmd[4]))) {
                // handle wait command
                if (built_cmd[4] == '\0') {
                    // no argument, wait on everything
                    while (wait(&r) > 0);
                }
                else {
                    // next character is whitespace, parse the args after it
                    char *endptr = built_cmd + 4;
                    char *wait_arg = trim_whitespace(endptr);
                    do {
                        pid_t pid = strtol(wait_arg, &endptr, 10);
                        if (*endptr != '\0' && !is_whitespace(*endptr)) {
                            // invalid number
                            break;
                        }
                        waitpid(pid, &r, 0);
                        wait_arg = trim_whitespace(endptr);
                    } while (*wait_arg != '\0');
                }
            }
            else if (len >= 4 && built_cmd[0] == 'e' && built_cmd[1] == 'x' && built_cmd[2] == 'i' &&
                     built_cmd[3] == 't' && (built_cmd[4] == '\0' || is_whitespace(built_cmd[4]))) {
                // handle exit command
                exit(0);
            }
            // otherwise, this is a normal command
            else {
                pid_t pid = fork1(); 
                if (pid == 0) {
                    runcmd(parsecmd(built_cmd));
                }
                else {
                    if (should_background) {
                        printf("%i [%s]\n", pid, start);
                    }
                    else {
                        // if there is no child waiting, this will immediately exit
                        wait(&r);
                    }
                }
            }
            if (cmd_needs_freeing) {
                free(built_cmd);
            }
            start = next_start;
        } while (next_start != NULL);
    }
    exit(0);
}

int fork1(void)
{
    int pid;
    
    pid = fork();
    if(pid == -1) {
        perror("fork");
        exit(-1);
    }
    return pid;
}

int execvp1(const char *file, char *const argv[])
{
    execvp(file, argv);
    fprintf(stderr, "error executing %s: ", file);
    perror("");
    exit(-1);
    // this will never be reached, but may make some compilers happy
    return -1;
}

int close1(int fd)
{
    int err;

    err = close(fd);
    if (err == -1) {
        perror("close");
        exit(-1);
    }
    return err;
}

int open1(const char *pathname, int flags, mode_t mode)
{
    int fd;
    
    fd = open(pathname, flags, mode);
    if (fd == -1) {
        perror("open");
        exit(-1);
    }
    return fd;
}

int pipe1(int filedes[2])
{
    int err;

    err = pipe(filedes);
    if (err == -1) {
        perror("pipe");
        exit(-1);
    }
    return err;
}

int dup1(int fd)
{
    int new_fd;

    new_fd = dup(fd);
    if (new_fd == -1) {
        perror("dup");
        exit(-1);
    }
    return new_fd;
}

struct cmd* execcmd(void)
{
    struct execcmd *cmd;

    cmd = malloc(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = ' ';
    return (struct cmd*)cmd;
}

struct cmd* redircmd(struct cmd *subcmd, char *file, int type)
{
    struct redircmd *cmd;

    cmd = malloc(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = type;
    cmd->cmd = subcmd;
    cmd->file = file;
    cmd->mode = (type == '<') ?  O_RDONLY : O_WRONLY|O_CREAT|O_TRUNC;
    cmd->fd = (type == '<') ? 0 : 1;
    return (struct cmd*)cmd;
}

struct cmd* pipecmd(struct cmd *left, struct cmd *right)
{
    struct pipecmd *cmd;

    cmd = malloc(sizeof(*cmd));
    memset(cmd, 0, sizeof(*cmd));
    cmd->type = '|';
    cmd->left = left;
    cmd->right = right;
    return (struct cmd*)cmd;
}

// Parsing

char whitespace[] = " \t\r\n\v";
char symbols[] = "<|>";

int gettoken(char **ps, char *es, char **q, char **eq)
{
    // ps is a pointer to a pointer to the start of the string, updated in the
    // function to point to the start of the next non-whitespace after the
    // token (or NULL if the token ends the string)
    // es marks the end of the passed in string
    // [q, eq] is the token -- includes the character after the symbol or the
    // whitespace / NULL after other tokens
    // returns 'a' if the token is non-symbol, NULL if the token is NULL, or
    // the symbol if the token is a symbol
    // note this still treats a symbol as such even if it's backslash escaped
    char *s;
    int ret;
    
    s = *ps;
    while(s < es && strchr(whitespace, *s))
        s++;
    // s,q now point to the first non-whitespace starting from *ps
    if(q)
        *q = s;
    // ret defaults to the first non-whitespace character (may be NULL)
    ret = *s;
    switch(*s) {
        case 0:
            break;
        case '|':
        case '<':
        case '>':
            // for pipe / redirect symbols, go the next chr
            s++;
            break;
        default:
            // if it's a non-symbol, ret 'a' and end at the end of the token (until we hit whitespace or symbol)
            ret = 'a';
            while(s < es && !strchr(whitespace, *s) && !strchr(symbols, *s))
                s++;
            break;
    }
    // s,eq now point to: NULL (end of string) or the character after the token
    if(eq)
        *eq = s;
    
    while(s < es && strchr(whitespace, *s))
        s++;
    *ps = s;
    return ret;
}

int peek(char **ps, char *es, char *toks)
{
    // get the next non-whitespace character updating the pointer *ps to point
    // to it (up to the end es) return true if the next character returned is
    // one of the characters in the token list toks (and is not NULL)
    char *s;
    
    s = *ps;
    while(s < es && strchr(whitespace, *s))
        s++;
    *ps = s;
    return *s && strchr(toks, *s);
}

int is_whitespace(char c)
{
    return c != '\0' && strchr(whitespace, c);
}

char *trim_whitespace(char *s)
{
    // return the start of the first non-whitespace character (including null
    // terminator as non-whitespace)
    while (is_whitespace(*s)) {
        s++;
    }
    return s;
}

char *trim_trailing_whitespace(char *s)
{
    // replace the first whitespace character on the end (if any) with a null terminator 
    // return the new end of the string
    char *e = s + strlen(s) - 1;
    while (e > s && is_whitespace(*e)) {
        e--;
    }
    if (is_whitespace(*(e + 1))) {
        *(e + 1) = '\0';
    }
    return e;
}

struct cmd *parseline(char**, char*);
struct cmd *parsepipe(char**, char*);
struct cmd *parseexec(char**, char*);

// make a copy of the characters in the input buffer, starting from s up to
// (but not incluing) es.
// null-terminate the copy to make it a string.
// the way this is used it is never freed, but fine because it's in the forked
// copy
char *mkcopy(char *s, char *es)
{
    int n = es - s;
    char *c = malloc(n+1);
    assert(c);
    strncpy(c, s, n);
    c[n] = 0;
    return c;
}

struct cmd* parsecmd(char *s)
{
    char *es;
    struct cmd *cmd;

    // es is a pointer to the null terminator
    es = s + strlen(s);
    // basically this will take the current position and go down all the
    // different command types (pipe, exec, redir) to build the final command
    cmd = parseline(&s, es);
    peek(&s, es, "");
    if(s != es) {
        fprintf(stderr, "leftovers: %s\n", s);
        exit(-1);
    }
    return cmd;
}

struct cmd *parseline(char **ps, char *es)
{
    struct cmd *cmd;
    // try pipe first
    cmd = parsepipe(ps, es);
    return cmd;
}

struct cmd *parsepipe(char **ps, char *es)
{
    struct cmd *cmd;

    // parse exec first, after we do, we'll see if a pipe comes after and turn
    // it into a pipe if so
    cmd = parseexec(ps, es);
    // update pointer to next non-whitespace, see if it's a pipe
    if(peek(ps, es, "|")) {
        // if it is, update the pointer to the next token
        gettoken(ps, es, 0, 0);
        // construct a pipe command with the lhs we got from exec + the rhs we
        // get from parsing exec again on the next token
        // It is important we do parsepipe recursively so we can chain pipes
        cmd = pipecmd(cmd, parsepipe(ps, es));
    }
    return cmd;
}

struct cmd *parseredirs(struct cmd *cmd, char **ps, char *es)
{
    int tok;
    char *q, *eq;

    // iteratively check for redirection tokens
    while(peek(ps, es, "<>")) {
        // if we get one, update ps to the next token and get the token
        tok = gettoken(ps, es, 0, 0);
        // see if it's a normal token and if so, get the token with q, eq (eq
        // is like the null terminator here, the character after the token)
        if(gettoken(ps, es, &q, &eq) != 'a') {
            fprintf(stderr, "missing file for redirection\n");
            exit(-1);
        }
        // check the token to know the direction, construct the command
        // note this will happen recursively (the cmd is what is passed in, or
        // the previously constructed command)
        switch(tok) {
            case '<':
                cmd = redircmd(cmd, mkcopy(q, eq), '<');
                break;
            case '>':
                cmd = redircmd(cmd, mkcopy(q, eq), '>');
                break;
        }
    }
    // return the redircmd (or the passed in command if there is no <> token)
    return cmd;
}

struct cmd *parseexec(char **ps, char *es)
{
    char *q, *eq;
    int tok, argc;
    struct execcmd *cmd;
    struct cmd *ret;
    
    // build the exec command, we will fill in the args (the space for the
    // pointers is allocated) but not the space to store the strings they point
    // to
    ret = execcmd();
    cmd = (struct execcmd*)ret;

    argc = 0;
    // check for redir tokens
    ret = parseredirs(ret, ps, es);
    // while the next part isn't a pipe (this will terminate the command, don't
    // need to check for <> because we already did that with the parseredirs
    // call) -- we do it this way so the pipe can construct both the lhs and rhs
    while(!peek(ps, es, "|")) {
        // get the next token, exit if it's the end of the string
        if((tok=gettoken(ps, es, &q, &eq)) == 0)
            break;
        // the argument must be a non-symbol
        if(tok != 'a') {
            fprintf(stderr, "syntax error\n");
            exit(-1);
        }
        // we've parsed the arg token, build the string and store it in argv
        cmd->argv[argc] = mkcopy(q, eq);
        argc++;
        if(argc >= MAXARGS) {
            fprintf(stderr, "too many args\n");
            exit(-1);
        }
        // have to check again, could have hit one of these after the last arg
        ret = parseredirs(ret, ps, es);
    }
    // null terminate the argv list as the exec syscall expects and return the
    // cmd
    cmd->argv[argc] = 0;
    return ret;
}
