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
#include <errno.h>
#include <sys/stat.h>
#include <fcntl.h>
#define READ 0
#define WRITE 1
#define BUFSIZE 1024

int activeWorkers = 0;

struct sync_mem_info {
    std::string source;
    std::string target;
    time_t last_sync; // saved for easier formatting and comparison for later
    std::string last_sync_formatted;
    int active;
    int in_queue;
    int cancel; // flag that prevents the pair from getting handled by a worker if its in the queue
    pid_t pid; // pid for finding pair that uses the worker in sigchld handler
};

// Directory pair data list 
std::list<sync_mem_info> sync_mem_info_store;
// Queue for passing directory pairs to workers
std::queue<std::string> DirPairQueue;
// flag to signal shutdown
int flag = 1;

std::string format_time(time_t sync_time) {
    char formatted[100];
    std::tm* timeinfo = std::localtime(&sync_time);
    std::strftime(formatted, sizeof(formatted), "[%Y-%m-%d %H:%M:%S]", timeinfo);
    return std::string(formatted);
}


void add_pair_info_to_list(std::string& source, std::string& target){
    sync_mem_info sync_info;
    sync_info.source = source;
    sync_info.target = target;
    sync_info.last_sync = 0; // hypothetically 0 init value
    sync_info.last_sync_formatted = "";
    sync_info.active = 0; // init to 0, later changes when a worker is syncing it 
    sync_info.in_queue = 1; // when adding a new pair to list it is getting pushed in the queue too
    sync_info.pid = -1; // directory inst being synced by a worker yet
    sync_info.cancel = 0;
    sync_mem_info_store.push_back(sync_info);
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
void push_and_save_info(char* dir_pair){
    char source[128], target[128];
    sscanf(dir_pair, "%s %s", source, target);
    std::string source_string(source);
    std::string target_string(target);
    add_pair_info_to_list(source_string, target_string);
    DirPairQueue.push(std::string(dir_pair));

}

void read_config_file(char *config){
    FILE* file = fopen(config, "r");
    if (file == NULL) {
        perror("Unable to open file");
        return;
    }

    char dir_pair[1024];
    while (fgets(dir_pair, sizeof(dir_pair), file)) {
        if(dir_pair[strlen(dir_pair) - 1] == '\n') dir_pair[strlen(dir_pair) - 1] = '\0'; //seperating dir pair strings
        push_and_save_info(dir_pair); 
    }
    fclose(file);
}

char *manager_command_response(char* buf){
    char* response = (char*) malloc(BUFSIZE);
    response[0] = '\0';
    char command[100], source[100], target[100];
    command[0] = source[0] = target[0] = '\0';
    char* buf_args = strtok(buf, " ");
    if (buf_args) strcpy(command, buf_args);

    //if they exist they get a non null diretory value
    buf_args = strtok(NULL, " ");
    if (buf_args) strcpy(source, buf_args);

    buf_args = strtok(NULL, " ");
    if (buf_args) strcpy(target, buf_args);
    time_t cur_time;
    time(&cur_time);

    if(strcmp(command, "add") == 0){
        bool found = false;
        for (auto sync_info = sync_mem_info_store.begin(); sync_info != sync_mem_info_store.end(); ++sync_info) {
            if (sync_info->source == source && sync_info->target == target) {
                found = true;
                if(sync_info->in_queue == 1 || sync_info->active == 1){
                    strcat(response, format_time(cur_time).c_str());
                    strcat(response, " Already in queue: ");
                    strcat(response, source);
                }
                break;
            }
        }
        char dir_pair[BUFSIZE];
        snprintf(dir_pair, sizeof(dir_pair), "%s %s", source, target);
        push_and_save_info(dir_pair);
        if (!found) {
            std::string source_string(source);
            std::string target_string(target);
            add_pair_info_to_list(source_string, target_string);
            strcat(response, format_time(cur_time).c_str());
            strcat(response, " Added directory: ");
            strcat(response, source);
            strcat(response, " -> ");
            strcat(response, target);
            strcat(response, "\n");
            strcat(response, format_time(cur_time).c_str());
            strcat(response, " Monitoring started for ");
            strcat(response, source);
        }
        strcat(response, "\n");  
    } else if(strcmp(command, "shutdown") == 0){
        flag = 0;
        strcat(response, format_time(cur_time).c_str());
        strcat(response, " Shutting down manager...\n");
        strcat(response, format_time(cur_time).c_str());
        strcat(response, " Waiting for all active workers to finish.\n");
        strcat(response, format_time(cur_time).c_str());
        strcat(response, " Processing remaining queued tasks.\n");
    } else if(strcmp(command, "cancel") == 0){
        bool found = false;
        for (auto sync_info = sync_mem_info_store.begin(); sync_info != sync_mem_info_store.end(); ++sync_info) {
            if (sync_info->source == source && sync_info->target == target) {
                found = true;
                if(sync_info->in_queue == 1 || sync_info->active == 1){
                    strcat(response, format_time(cur_time).c_str());
                    strcat(response, " Already in queue: ");
                    strcat(response, source);
                }
                break;
            }
        }
        snprintf(response, sizeof(response), "%s Monitoring stopped for %s\n", format_time(cur_time).c_str(), source.c_str());
    }
    return response;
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
    // named pipes
    const char* in = "fss_in";
    const char* out = "fss_out";

    if(mkfifo(in, 0666) == -1 && errno != EEXIST){
        perror("fss_in");
        exit(6);
    }

    if(mkfifo(out, 0666) == -1 && errno != EEXIST){
        perror("fss_out");
        exit(6);
    }

    int in_fd = open("fss_in", O_RDONLY); //block to wait for fss_console to start
    int out_fd = open("fss_out", O_WRONLY);

    fcntl(in_fd, F_SETFL, O_NONBLOCK); //setting read pipe to nonblock 

    // transfer directories from config to queue
    read_config_file(config_file);

    static struct sigaction act;
    act.sa_handler=sigchld_handler;
    sigfillset(&(act.sa_mask));
    sigaction(SIGCHLD, &act, NULL);

    char source[128], target[128];
    char *res = NULL;
    while (flag) {
        char pipebuf[BUFSIZE] = {0};
        ssize_t nbytes = read(in_fd, pipebuf, BUFSIZE);
        if (nbytes < 0) {
            if (errno != EAGAIN) {
                perror("reading pipe");
            }
        } else if(nbytes > 0){
            printf("Command: %s\n", pipebuf);
            res = manager_command_response(pipebuf);
            pipebuf[nbytes] = '\0'; 
            if(flag){ // if shutdown response is sent later so that all workers complete
                nbytes = write(out_fd, res, strlen(res)); // response to fss_console
                free(res);
            }
        }


        if(activeWorkers < worker_limit && !DirPairQueue.empty()) {
            // pop pair
            sscanf(DirPairQueue.front().c_str(), "%s %s", source, target);
            printf("Source: %s, Target: %s\n", source, target);
            DirPairQueue.pop();
            std::string source_string(source);
            std::string target_string(target);
            sync_mem_info* pair_info = nullptr;
            for (auto& sync_info : sync_mem_info_store) { //searching in list
                if (sync_info.source == source_string && sync_info.target == target_string) {
                    pair_info = &sync_info;
                    break;
                }
            }

            pair_info->in_queue = 0;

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
                pair_info->pid = pid;
                pair_info->active = 1;
                close(p[WRITE]);
                ssize_t n;
                while((n = read(p[READ], exec_report_buf, sizeof(exec_report_buf)-1)) > 0) {
                    exec_report_buf[n] = '\0';
                }
                close(p[READ]);
                printf("EXEC REPORT THROUGH PIPE:\n%s", exec_report_buf);
            }
        }
    }
    if(!flag){ //complete shutdown response to fss_console
        time_t cur_time;
        time(&cur_time);
        strcat(res, format_time(cur_time).c_str());
        strcat(res, " Manager shutdown complete.\n");
        ssize_t nbytes;
        printf("%s", res);
        if((nbytes = write(out_fd, res, strlen(res))) == -1){
            perror("pipe writing"); 
            exit(2); 
        }
        free(res);
    }
    close(in_fd);
    close(out_fd);
    return 0;
}