#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <sys/wait.h>
#include <cstring>
#include <queue>
#include <string>
#include <ctime>
#include <iostream>
#include <list>
#define READ 0
#define WRITE 1

int activeWorkers = 0;

struct sync_mem_info {
    std::string source;
    std::string target;
    time_t last_sync; // saved for easier formatting and comparison for later
    std::string last_sync_formatted;
    int active;
    pid_t pid; // pid for finding pair that uses the worker in sigchld handler
};

// Directory pair data list 
std::list<sync_mem_info> sync_mem_info_store;

std::string format_time(time_t sync_time) {
    char formatted[100];
    std::tm* timeinfo = std::localtime(&sync_time);
    std::strftime(formatted, sizeof(formatted), "%Y-%m-%d %H:%M:%S", timeinfo);
    return std::string(formatted);
}


void add_pair_info_to_list(std::list<sync_mem_info>& list, std::string& source, std::string& target){
    sync_mem_info sync_info;
    sync_info.source = source;
    sync_info.target = target;
    sync_info.last_sync = 0; // hypothetically 0 init value
    sync_info.last_sync_formatted = "";
    sync_info.active = 0; // init to 0, later changes when a worker is syncing it 
    sync_info.pid = -1; // directory inst being synced by a worker yet
    list.push_back(sync_info);
}

void sigchld_handler(int signal){
    pid_t pid;
    int status;
    pid = waitpid(-1, &status, 0); // WNOHANG for non blocking

    if(pid > 0){
        if(WIFEXITED(status)) {
            activeWorkers--;
            printf("Child %d exited. Status: %d\n", pid, WEXITSTATUS(status));

            // Updating sync time
            for (auto& sync_info : sync_mem_info_store) {
                if (sync_info.pid == pid) {
                    sync_info.active = 0;
                    time(&sync_info.last_sync);
                    sync_info.last_sync_formatted = format_time(sync_info.last_sync); // updated time formatted
                    break;
                }
            }
        }
        else printf("Child %d ended unexpectedly\n", pid);
    }
}

// save data every time we push into queue
void push_and_save_info(std::list<sync_mem_info>& list, std::queue<std::string>& Queue, char* dir_pair){
    char source[128], target[128];
    sscanf(dir_pair, "%s %s", source, target);
    std::string source_string(source);
    std::string target_string(target);
    add_pair_info_to_list(list, source_string, target_string);
    Queue.push(std::string(dir_pair));
}

void read_config_file(char *config, std::queue<std::string>& Queue, std::list<sync_mem_info>& list){
    FILE* file = fopen(config, "r");
    if (file == NULL) {
        perror("Unable to open file");
        return;
    }

    char dir_pair[1024];
    while (fgets(dir_pair, sizeof(dir_pair), file)) {
        if(dir_pair[strlen(dir_pair) - 1] == '\n') dir_pair[strlen(dir_pair) - 1] = '\0'; //seperating dir pair strings
        push_and_save_info(list, Queue, dir_pair); 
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
    read_config_file(config_file, DirPairQueue, sync_mem_info_store);

    static struct sigaction act;
    act.sa_handler=sigchld_handler;
    sigfillset(&(act.sa_mask));
    sigaction(SIGCHLD, &act, NULL);

    char source[128], target[128];
    while (activeWorkers < worker_limit && !DirPairQueue.empty()) {
        // pop pair
        sscanf(DirPairQueue.front().c_str(), "%s %s", source, target);
        printf("Source: %s, Target: %s\n", source, target);
        DirPairQueue.pop();

        char exec_report_buf[1024];
        int p[2];
        if (pipe(p)==-1) { perror("pipe call"); exit(1);}
        
        pid_t pid = fork();

        if(pid == 0){

            // ***ADD MUTEX FOR NON COLLISION OF ACTIVE WORKERS 
            activeWorkers++;
            close(p[READ]); // closing read
            dup2(p[WRITE], 1); // redirect stdout to pipe
            close(p[WRITE]);
            
            const char *args[] = {"worker", source, target, "ALL", "FULL", NULL};
            execvp("./worker", (char* const*)args);
            perror("execvp failed");
            exit(1);
        } else{
            //saving child's pid to update later in sigchld handler the sync time + active 1
            std::string source_string(source);
            std::string target_string(target);
            for (auto& sync_info : sync_mem_info_store) {
                if (sync_info.source == source_string && sync_info.target == target_string) {
                    sync_info.pid = pid;
                    sync_info.active = 1;
                    break;
                }
            }
            close(p[WRITE]);
            ssize_t n;
            while((n = read(p[READ], exec_report_buf, sizeof(exec_report_buf)-1)) > 0) {
                exec_report_buf[n] = '\0';
            }
            close(p[READ]);
            printf("EXEC REPORT THROUGH PIPE:\n%s", exec_report_buf);
        }
    }
    return 0;
}