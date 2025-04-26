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
#include <sys/inotify.h>
#define READ 0
#define WRITE 1
#define BUFSIZE 1024

int activeWorkers = 0;

struct sync_mem_info {
    std::string source;
    std::string target;
    std::string command; // for inotify (add/del/mod/full)
    std::string inotify_filename; // file that was updated and detected by inotify
    time_t last_sync; // saved for easier formatting and comparison for later
    std::string last_sync_formatted;
    int active; // getting handled by worker
    int in_queue;
    int sync; // flag for sync command
    char* syncmsg;   
    int cancel; // flag that prevents the pair from getting handled by a worker if its in the queue
    pid_t pid; // pid for finding pair that uses the worker in sigchld handler
    int wd; // watch descriptor for inotify
    int error_count; //last sync error count 
};

// Directory pair data list 
std::list<sync_mem_info> sync_mem_info_store;
// Queue for passing directory pairs to workers
std::queue<std::string> DirPairQueue;
// flag to signal shutdown
int flag = 1;
// inotify global var
int inotify_fd;
int out_fd; // global, used in sigchld

std::string format_time(time_t sync_time) {
    char formatted[100];
    std::tm* timeinfo = std::localtime(&sync_time);
    std::strftime(formatted, sizeof(formatted), "[%Y-%m-%d %H:%M:%S]", timeinfo);
    return std::string(formatted);
}


void add_pair_info_to_list(std::string& source, std::string& target){
    for (auto& sync_info : sync_mem_info_store) { // prevent source getting attached to mroe targets
        if (sync_info.source == source) {
            return;
        }
    }
    sync_mem_info sync_info;
    sync_info.source = source;
    sync_info.target = target;
    sync_info.inotify_filename = "ALL";
    sync_info.command = "FULL";
    sync_info.last_sync = 0; // hypothetically 0 init value
    sync_info.last_sync_formatted = "";
    sync_info.active = 0; // init to 0, later changes when a worker is syncing it 
    sync_info.in_queue = 1; // when adding a new pair to list it is getting pushed in the queue too
    sync_info.pid = -1; // directory inst being synced by a worker yet
    sync_info.cancel = 0;
    sync_info.sync = 0;
    sync_info.wd = -1; // watch descriptor -1 declared as not watched
    sync_info.error_count = 0;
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
                    sync_info.command = "FULL"; // changing command to default 
                    sync_info.inotify_filename = "ALL";
                    if(sync_info.sync == 1){
                        time_t cur_time;
                        time(&cur_time);
                        snprintf(sync_info.syncmsg + strlen(sync_info.syncmsg), BUFSIZE - strlen(sync_info.syncmsg), "%s Sync completed %s -> %s\n", format_time(cur_time).c_str(), sync_info.source.c_str(), sync_info.target.c_str());
                        ssize_t nbytes;
                        if((nbytes = write(out_fd, sync_info.syncmsg, strlen(sync_info.syncmsg))) == -1){
                            perror("pipe writing"); 
                            exit(2); 
                        }
                        free(sync_info.syncmsg);
                        sync_info.syncmsg = NULL;
                        sync_info.sync = 0;
                    }
                    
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

    sync_mem_info* pair_info = nullptr;
    bool found = false;

    for (auto& sync_info : sync_mem_info_store) {
        if (sync_info.source == source) {
            found = true;
            pair_info = &sync_info;
            break;
        }
    }

    if(strcmp(command, "add") == 0){
        if(found){
            if(pair_info->target == target) {
                if(pair_info->in_queue == 1 || pair_info->active == 1){
                    snprintf(response, BUFSIZE, "%s Already in queue: %s\n",format_time(cur_time).c_str(), source);
                    return response;
                }
            } else return NULL; // no action if source has a different target
        }
        char dir_pair[BUFSIZE];
        snprintf(dir_pair, sizeof(dir_pair), "%s %s", source, target);
        push_and_save_info(dir_pair);
        std::string source_string(source);
        std::string target_string(target);
        add_pair_info_to_list(source_string, target_string);
        snprintf(response, BUFSIZE, "%s Added directory: %s -> %s\n%s Monitoring started for %s\n", format_time(cur_time).c_str(), source, target,format_time(cur_time).c_str(), source);
    } else if(strcmp(command, "shutdown") == 0){
        flag = 0;
        snprintf(response, BUFSIZE, "%s Shutting down manager...\n%s Waiting for all active workers to finish.\n%s Processing remaining queued tasks.\n",format_time(cur_time).c_str(), format_time(cur_time).c_str(), format_time(cur_time).c_str());
    } else if(strcmp(command, "status") == 0) {
        if(found){
            if(pair_info->wd != -1) { // if its being monitored
                std::string time_trimmed = pair_info->last_sync_formatted.substr(1, pair_info->last_sync_formatted.length() - 2);
                snprintf(response, BUFSIZE, "%s Status requested for %s\nDirectory: %s\nTarget: %s\nLast Sync: %s\nErrors: %d\nStatus: Active\n", format_time(cur_time).c_str(), source, source, pair_info->target.c_str(), time_trimmed.c_str(), pair_info->error_count);
            } else{
                snprintf(response, BUFSIZE, "%s Directory not monitored: %s\n", format_time(cur_time).c_str(), source);
            }
        } else {
            snprintf(response, BUFSIZE, "%s Directory not monitored: %s\n", format_time(cur_time).c_str(), source);
        }
    } else if(strcmp(command, "cancel") == 0){
        if(pair_info->wd == -1) snprintf(response, BUFSIZE, "%s Directory not monitored: %s\n", format_time(cur_time).c_str(), source);
        else{
            inotify_rm_watch(inotify_fd, pair_info->wd);
            pair_info->wd = -1;
            snprintf(response, BUFSIZE, "%s Monitoring stopped for %s\n", format_time(cur_time).c_str(), source);
        }
    } else if(strcmp(command, "sync") == 0){
        if(found) {
            pair_info->syncmsg = (char*) malloc(BUFSIZE);
            pair_info->sync = 1;
            if(pair_info->active == 1) snprintf(pair_info->syncmsg, BUFSIZE, "%s Sync already in progress %s\n", format_time(cur_time).c_str(), source);
            else snprintf(pair_info->syncmsg, BUFSIZE, "%s Syncing directory: %s -> %s\n", format_time(cur_time).c_str(), source, pair_info->target.c_str());
            std::string pair_str = pair_info->source + " " + pair_info->target;
            push_and_save_info((char*)pair_str.c_str());
            snprintf(response, BUFSIZE, "x"); // returning "x" to stop the writing in pipe later
        } else snprintf(response, BUFSIZE, "%s Directory: %s does not exist in sync_info_mem_store\n", format_time(cur_time).c_str(), source);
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
    // inotify init
    inotify_fd = inotify_init1(IN_NONBLOCK);
    if(inotify_fd < 0){
        perror("inotify");
        exit(1);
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

    int in_fd = open("fss_in", O_RDONLY);   // Blocking mode
    out_fd = open("fss_out", O_WRONLY); // Blocking mode

    fcntl(in_fd, F_SETFL, O_NONBLOCK);

    // transfer directories from config to queue
    read_config_file(config_file);

    static struct sigaction act;
    act.sa_handler=sigchld_handler;
    sigfillset(&(act.sa_mask));
    sigaction(SIGCHLD, &act, NULL);

    char source[128], target[128];
    char *res = NULL;
    ssize_t nbytes;
    while (flag) {
        char pipebuf[BUFSIZE] = {0};
        nbytes = read(in_fd, pipebuf, BUFSIZE);
        if (nbytes < 0) {
            if (errno != EAGAIN) {
                perror("reading pipe");
            }
        } else if(nbytes > 0){
            res = manager_command_response(pipebuf);
            pipebuf[nbytes] = '\0'; 
            if(flag){ // if shutdown, response is sent later so that all workers complete
                if(strcmp(res, "x") != 0){
                    if (res != NULL) {
                        nbytes = write(out_fd, res, strlen(res)); // response to fss_console
                    } else { //case of trying to assign a new target to a source
                        nbytes = write(out_fd, "Invalid\n", strlen("Invalid\n"));
                    }
                    if (nbytes < 0) {
                        perror("writing pipe");
                    }
                }
                free(res);
            }
        }


        if(activeWorkers <= worker_limit && !DirPairQueue.empty()) {
            // pop pair
            sscanf(DirPairQueue.front().c_str(), "%s %s", source, target);
            printf("Source: %s, Target: %s\n", source, target);
            DirPairQueue.pop();
            std::string source_string(source);
            std::string target_string(target);
            sync_mem_info* pair_info = nullptr;

            int wd = inotify_add_watch(inotify_fd, source, IN_MODIFY | IN_CREATE | IN_DELETE); //if watch has been set before returns same watch descriptor
            if (wd < 0) {
                perror("inotify watch");
                exit(1);
            }
            printf("Hi\n");
            for (auto& sync_info : sync_mem_info_store) { //searching in list
                if (sync_info.source == source_string && sync_info.target == target_string) {
                    pair_info = &sync_info;
                    break;
                }
            }
            printf("Hi\n");
            pair_info->in_queue = 0;
            pair_info->wd = wd; // storing wd to later find which source dir has changes
            printf("WD: %d\n", wd);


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
                const char *args[] = {"worker", source, target, pair_info->inotify_filename.c_str(), pair_info->command.c_str(), NULL};
                execvp("./worker", (char* const*)args);
                perror("execvp failed");
                exit(1);
            } else{
                activeWorkers++;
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
                int error_count = 0;
                char* errors_start = strstr(exec_report_buf, "ERRORS:\n");
                char* report_end = strstr(exec_report_buf, "EXEC_REPORT_END\n");
                errors_start += strlen("ERRORS:\n");

                for (char* c = errors_start; c < report_end; ++c) {
                    if (*c == '\n') {
                        error_count++;
                    }
                }
                pair_info->error_count = error_count;
            }

        }
        // Detecting changes in directories
        char event_buffer[BUFSIZE];
        nbytes = read(inotify_fd, event_buffer, BUFSIZE);
        if (nbytes < 0) {
            if (errno != EAGAIN) {
                perror("inotify read");
            }
        }
        for(int i = 0; i < nbytes;){
            struct inotify_event* event = (struct inotify_event*) &event_buffer[i];
            for (auto& sync_info : sync_mem_info_store) { 
                if (sync_info.wd == event->wd) {
                    std::string pair_str = sync_info.source + " " + sync_info.target;
                    if(event->mask & IN_MODIFY) sync_info.command = "MODIFIED";
                    else if(event->mask & IN_CREATE) sync_info.command = "ADD";
                    else if(event->mask & IN_DELETE) sync_info.command = "DELETED";
                    sync_info.inotify_filename = std::string(event->name);
                    if(sync_info.in_queue == 0) push_and_save_info((char*)pair_str.c_str()); // if its not in queue add it
                }
            }
            // increment by the length of the file + the size of the struct
            i += event->len + sizeof(struct inotify_event);
        }
    }
    if(!flag){ //complete shutdown response to fss_console
        time_t cur_time;
        time(&cur_time);
        strcat(res, format_time(cur_time).c_str());
        strcat(res, " Manager shutdown complete.\n");
        if((nbytes = write(out_fd, res, strlen(res))) == -1){
            perror("pipe writing"); 
            exit(2); 
        }
        free(res);
    }
    close(inotify_fd);
    close(in_fd);
    close(out_fd);
    return 0;
}