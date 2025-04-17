#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <cstring>
#define READ 0
 #define WRITE 1

void sgichld_handler(int signal){
    pid_t pid;
    int status;
    pid = waitpid(-1, &status, 0); // WNOHANG for non blocking

    if(pid > 0){
        if(WIFEXITED(status)) printf("Child %d exited. Status: %d\n", pid, WEXITSTATUS(status));
        else printf("Child %d ended unexpectedly\n", pid);
    }
}


int main(int argc, char *argv[]) {

    // args handler
    char *manager_log = NULL;
    char *config_file = NULL;
    int worker_limit = 5; 

    for(int i = 1; i < argc; i++){\
        if(i + 1 < argc){
            if(strcmp(argv[i], "-l") == 0) manager_log = argv[++i];
            else if(strcmp(argv[i], "-c") == 0) config_file = argv[++i];
            else if(strcmp(argv[i], "-n") == 0) worker_limit = atoi(argv[++i]);
        }
    }


    // check todo

    char exec_report_buf[1024];
    int p[2];
    if (pipe(p)==-1) { perror("pipe call"); exit(1);}
    
    static struct sigaction act;
    act.sa_handler=sgichld_handler;
    sigfillset(&(act.sa_mask));
    sigaction(SIGCHLD, &act, NULL);
    
    pid_t pid = fork();

    if(pid == 0){
        close(p[READ]); // closing read
        dup2(p[WRITE], 1); // redirect stdout to pipe
        close(p[WRITE]);
        
        const char *args[] = {"worker", "folder1", "folder2", "new", "ADD", NULL};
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

    sleep(1);
    return 0;
}