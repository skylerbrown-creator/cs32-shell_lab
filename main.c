#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <errno.h>

#define MAX_LINE 101
#define MAX_TOKENS 64

extern char **environ;

int tokenize(const char *command, char tokens[MAX_TOKENS][MAX_LINE]) {
    char buf[MAX_LINE];
    strncpy(buf, command, MAX_LINE - 1);
    buf[MAX_LINE - 1] = '\0';

    int count = 0;
    char *saveptr;
    char *tok = strtok_r(buf, " \t\r\n\f\v", &saveptr);
    while (tok != NULL && count < MAX_TOKENS) {
        strncpy(tokens[count], tok, MAX_LINE - 1);
        tokens[count][MAX_LINE - 1] = '\0';
        count++;
        tok = strtok_r(NULL, " \t\r\n\f\v", &saveptr);
    }
    return count;
}

int is_operator(const char *tok) {
    return (strcmp(tok, "<") == 0 || strcmp(tok, ">") == 0 || strcmp(tok, "|") == 0);
}

typedef struct {
    char *argv[MAX_TOKENS + 1];
    char *input_file;
    char *output_file;
    int valid;
} command_t;

command_t parse_single_command(char tokens[MAX_TOKENS][MAX_LINE], int start, int end) {
    command_t cmd;
    cmd.input_file = NULL;
    cmd.output_file = NULL;
    cmd.valid = 1;
    int argc = 0;
    for (int i = start; i < end; i++) {
        if (strcmp(tokens[i], "<") == 0) {
            if (i + 1 >= end || is_operator(tokens[i + 1])) {
                cmd.valid = 0;
                return cmd;
            }
            cmd.input_file = tokens[i + 1];
            i++;
        }
        else if (strcmp(tokens[i], ">") == 0) {
            if (i + 1 >= end || is_operator(tokens[i + 1])) {
                cmd.valid = 0;
                return cmd;
            }
            cmd.output_file = tokens[i + 1];
            i++;
        }
        else {
            cmd.argv[argc++] = tokens[i];
        }
    }
    cmd.argv[argc] = NULL;
    if (argc == 0) {
        cmd.valid = 0;
    }
    return cmd;
}

int find_pipe_positions(char tokens[MAX_TOKENS][MAX_LINE], int ntokens, int pipe_positions[MAX_TOKENS]) {
    int count = 0;
    for (int i = 0; i < ntokens; i++) {
        if (strcmp(tokens[i], "|") == 0) {
            pipe_positions[count++] = i;
        }
    }
    return count;
}

int run_pipeline(command_t cmds[], int num_cmds, int exit_codes[]) {
    pid_t pids[MAX_TOKENS];
    int pipes[MAX_TOKENS][2];
    for (int i = 0; i < num_cmds - 1; i++) {
        if (pipe(pipes[i]) < 0) {
            fprintf(stderr, "pipe failed: %s\n", strerror(errno));
            return 0;
        }
    }
    int fork_failed = 0;
    for (int i = 0; i < num_cmds; i++) {
        pid_t child_pid = fork();
        if (child_pid < 0) {
            fprintf(stderr, "fork failed: %s\n", strerror(errno));
            fork_failed = 1;
            pids[i] = -1;
            continue;
        }
        if (child_pid == 0) {
            if (i > 0) {
                dup2(pipes[i - 1][0], STDIN_FILENO);
            }
            if (i < num_cmds - 1) {
                dup2(pipes[i][1], STDOUT_FILENO);
            }
            for (int j = 0; j < num_cmds - 1; j++) {
                close(pipes[j][0]);
                close(pipes[j][1]);
            }
            if (cmds[i].input_file != NULL) {
                int fd = open(cmds[i].input_file, O_RDONLY);
                if (fd < 0) {
                    fprintf(stderr, "%s: No such file or directory\n", cmds[i].input_file);
                    exit(1);
                }
                dup2(fd, STDIN_FILENO);
                close(fd);
            }
            if (cmds[i].output_file != NULL) {
                int fd = open(cmds[i].output_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
                if (fd < 0) {
                    fprintf(stderr, "%s: No such file or directory\n", cmds[i].output_file);
                    exit(1);
                }
                dup2(fd, STDOUT_FILENO);
                close(fd);
            }
            execve(cmds[i].argv[0], cmds[i].argv, environ);
            fprintf(stderr, "%s: No such file or directory\n", cmds[i].argv[0]);
            exit(127);
        }
        pids[i] = child_pid;
    }
    for (int i = 0; i < num_cmds - 1; i++) {
        close(pipes[i][0]);
        close(pipes[i][1]);
    }
    for (int i = 0; i < num_cmds; i++) {
        if (pids[i] < 0) {
            continue;
        }
        int status;
        waitpid(pids[i], &status, 0);
        exit_codes[i] = WIFEXITED(status) ? WEXITSTATUS(status) : 1;
    }
    return !fork_failed;
}

void parse_and_run_command(const char *command) {
    char tokens[MAX_TOKENS][MAX_LINE];
    int ntokens = tokenize(command, tokens);
    if (ntokens == 0) {
        fprintf(stderr, "invalid command\n");
        return;
    }
    if (strcmp(tokens[0], "exit") == 0) {
        exit(0);
    }
    int pipe_positions[MAX_TOKENS];
    int num_pipes = find_pipe_positions(tokens, ntokens, pipe_positions);
    int num_cmds = num_pipes + 1;
    command_t cmds[MAX_TOKENS];
    int seg_start = 0;
    for (int i = 0; i < num_cmds; i++) {
        int seg_end = (i < num_pipes) ? pipe_positions[i] : ntokens;
        cmds[i] = parse_single_command(tokens, seg_start, seg_end);
        if (!cmds[i].valid) {
            fprintf(stderr, "invalid command\n");
            return;
        }
        seg_start = seg_end + 1;
    }
    int exit_codes[MAX_TOKENS];
    int all_forked = run_pipeline(cmds, num_cmds, exit_codes);
    if (!all_forked) {
        return;
    }
    for (int i = 0; i < num_cmds; i++) {
        printf("exit status: %d\n", exit_codes[i]);
    }
}

int main(void) {
    char line[MAX_LINE];

    while (1) {
        printf("> ");
        fflush(stdout);
        if (fgets(line, sizeof(line), stdin) == NULL)
            break;
        line[strcspn(line, "\n")] = '\0';
        parse_and_run_command(line);
    }
    
    return 0;
}