#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <cstring>
#include <queue>
#include <string>
#define READ 0
#define WRITE 1

int activeWorkers = 0;

void sgichld_handler(int signal){
    pid_t pid;
    int status;
    pid = waitpid(-1, &status, 0); // WNOHANG for non blocking

    if(pid > 0){
        if(WIFEXITED(status)) {
            activeWorkers--;
            printf("Child %d exited. Status: %d\n", pid, WEXITSTATUS(status));
        }
        else printf("Child %d ended unexpectedly\n", pid);
    }
}

void read_config_file(char *config, std::queue<std::string>& Queue){
    FILE* file = fopen(config, "r");
    if (file == NULL) {
        perror("Opening config file");
        return;
    }

    char dir_pair[1024];
    while (fgets(dir_pair, sizeof(dir_pair), file)) {
        if(dir_pair[strlen(dir_pair) - 1] == '\n') dir_pair[strlen(dir_pair) - 1] = '\0'; //seperating dir pair strings
        Queue.push(std::string(dir_pair));
    }
    fclose(file);
}



int main(int argc, char *argv[]) {
    // args handler
    char *manager_log = NULL;
    char *config_file = NULL;
    int worker_limit = 5; 

    for(int i = 1; i < argc; i++){
        if(i + 1 < argc){
            if(strcmp(argv[i], "-l") == 0) manager_log = argv[++i];
            else if(strcmp(argv[i], "-c") == 0) config_file = argv[++i];
            else if(strcmp(argv[i], "-n") == 0) worker_limit = atoi(argv[++i]);
        }
    }

    // transfer directories from config to queue
    std::queue<std::string> DirPairQueue;
    read_config_file(config_file, DirPairQueue);

    static struct sigaction act;
    act.sa_handler=sgichld_handler;
    sigfillset(&(act.sa_mask));
    sigaction(SIGCHLD, &act, NULL);

    char source[128], target[128];
    while (activeWorkers < worker_limit && !DirPairQueue.empty()) {
        // pop pair
        sscanf(DirPairQueue.front().c_str(), "%s %s", source, target);
        DirPairQueue.pop();

        char exec_report_buf[1024];
        int p[2];
        if (pipe(p)==-1) { perror("pipe call"); exit(1);}
        
        pid_t pid = fork();
        if(pid == 0){
            activeWorkers++;
            close(p[READ]); // closing read
            dup2(p[WRITE], 1); // redirect stdout to pipe
            close(p[WRITE]);
            
            const char *args[] = {"worker", source, target, "ALL", "FULL", NULL}; // ***change later because no fss console 
            execvp("./worker", (char* const*)args);
            perror("execvp failed");
            exit(1);
        } else{
            close(p[WRITE]);
            ssize_t n;
            while((n = read(p[READ], exec_report_buf, sizeof(exec_report_buf)-1)) > 0) {
                exec_report_buf[n] = '\0';
            }
            close(p[READ]);
            printf("EXEC REPORT THROUGH PIPE:\n %s", exec_report_buf);
        }
    }
    return 0;
}