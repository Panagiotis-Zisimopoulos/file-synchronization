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
#include <poll.h>
#define READ 0
#define WRITE 1
#define BUFSIZE 1024

int activeWorkers = 0, worker_limit = 5;
int test = 0;

struct sync_mem_info {
    std::string source;
    std::string target;
    time_t last_sync; // Χρονος τελευταίου συγχρονισμού (μορφη από time())
    std::string last_sync_formatted;
    int active; // 1/0 αν ειναι σε worker
    int in_queue;
    int sync; // Αν έχει δθεί η εντολή sync
    char* syncmsg;   
    pid_t pid; // pid του worker για να χρησιμοποιηθεί στο SIGCHLD
    int wd; // watch descriptor για το inotify
    int error_count; // err count για τον τελευταιο συγχρονισμό  
    int pipefd;
    std::string command;
};

struct DirPair {
    std::string pair;
    std::string command;
    std::string filename;
};

// Λίστα για τα ζεύγη source-target
std::list<sync_mem_info> sync_mem_info_store;
// Ουρά για τα ζεύγη
std::queue<DirPair> DirPairQueue;
// flag για το shutdown
int flag = 1, done = 0;
// inotify global μεταβλητη γιατι χρησιμοποιείται σε συναρτήσεις
int inotify_fd;
int out_fd; // χρησιμοποιείται και στην SIGCHLD
char *manager_log;

std::string format_time(time_t sync_time) {
    char formatted[100];
    std::tm* timeinfo = std::localtime(&sync_time);
    std::strftime(formatted, sizeof(formatted), "[%Y-%m-%d %H:%M:%S]", timeinfo);
    return std::string(formatted);
}

void add_pair_info_to_list(std::string& source, std::string& target){
    flag = 0;
    sync_mem_info sync_info;
    for (auto& sync_info : sync_mem_info_store) { // Δεν επιτρέπει το source να εχει πανω από ένα target
        if (sync_info.source == source) {
            flag = 1;
            int wd = inotify_add_watch(inotify_fd, source.c_str(), IN_MODIFY | IN_CREATE | IN_DELETE);
            if (wd < 0) {
                perror("inotify watch");
                exit(1);
            }
            sync_info.wd = wd;
        }
    }
    if(flag) return;
    sync_info.source = source;
    sync_info.target = target;
    sync_info.last_sync = 0; 
    sync_info.last_sync_formatted = "";
    sync_info.active = 0;
    sync_info.in_queue = 1; // όταν προστίθεται στη λιστα ένας νεός source μπαίνει και στην ουρά
    sync_info.pid = -1; // Αν δεν γινεται συγχρονισμός από worker δινεται η τιμή -1
    sync_info.sync = 0;
    sync_info.error_count = 0;
    sync_info.pipefd = -1;
    int wd = inotify_add_watch(inotify_fd, source.c_str(), IN_MODIFY | IN_CREATE | IN_DELETE);
    if (wd < 0) {
        perror("inotify watch");
        exit(1);
    }
    sync_info.wd = wd; // αποθηκευτεται ώστε αργότερα να ξέρουμε ποια sources αρακολουθούνται
    sync_mem_info_store.push_back(sync_info);
}

void give_job_to_worker(){
    char source[128], target[128];
    if(activeWorkers < worker_limit && !DirPairQueue.empty()) {
            // pop ζευγους από την ουρά
            std::string pair = DirPairQueue.front().pair;
            std::string filename = DirPairQueue.front().filename;
            std::string command = DirPairQueue.front().command;
            
            DirPairQueue.pop();
            sscanf(pair.c_str(), "%s %s", source, target);

            std::string source_string(source);
            std::string target_string(target);
            sync_mem_info* pair_info = nullptr;

            for (auto& sync_info : sync_mem_info_store) {
                if (sync_info.source == source_string && sync_info.target == target_string) {
                    pair_info = &sync_info;
                    break;
                }
            }
            pair_info->command = command;

            pair_info->in_queue = 0; // δεν ειναι πλέον στην ουρα

            char exec_report_buf[1024];
            int p[2];
            if (pipe(p)==-1) { perror("pipe call"); exit(1);}
            pid_t pid = fork();

            if(pid == 0){
                close(p[READ]); // κλείσιμο του read
                dup2(p[WRITE], 1); // ανακατεύθυνση του stout στο pipe
                close(p[WRITE]);
                const char *args[] = {"worker", source, target, filename.c_str(), command.c_str(), NULL};
                execvp("./worker", (char* const*)args);
                perror("execvp failed");
                exit(1);
            } else{
                activeWorkers++;
                pair_info->pid = pid; // χρησιμοποιείται αργότερα για να ενημερωθεί sync_time
                pair_info->active = 1;
                close(p[WRITE]);
                pair_info->pipefd = p[READ];
            }
        }
}

void sigchld_handler(int signal){
    pid_t pid;
    int status;
    
    while ((pid = waitpid(-1, &status, WNOHANG))) {
        if (pid <= 0) break;
        
        if(WIFEXITED(status)) {
            activeWorkers--;

            for (auto& sync_info : sync_mem_info_store) {
                if (sync_info.pid == pid) {
                    sync_info.active = 0;
                    time(&sync_info.last_sync);
                    sync_info.last_sync_formatted = format_time(sync_info.last_sync);
                    if(sync_info.sync == 1){ // τυπ΄ώνεται εδώ το μήνυμα της sync και γράφεται στο pipe
                        time_t cur_time;
                        time(&cur_time);
                        snprintf(sync_info.syncmsg + strlen(sync_info.syncmsg), BUFSIZE - strlen(sync_info.syncmsg), "%s Sync completed %s -> %s\n", format_time(cur_time).c_str(), sync_info.source.c_str(), sync_info.target.c_str());
                        ssize_t nbytes;
                        if((nbytes = write(out_fd, sync_info.syncmsg, strlen(sync_info.syncmsg))) == -1){
                            perror("pipe writing"); 
                            exit(2); 
                        }

                        FILE* manager_file = fopen(manager_log, "a");
                        if (manager_file == NULL) {
                            perror("Unable to open file");
                        }
                        printf("%s", sync_info.syncmsg);
                        fprintf(manager_file, "%s", sync_info.syncmsg);
                        fflush(manager_file);
                        fclose(manager_file);

                        free(sync_info.syncmsg);
                        sync_info.syncmsg = NULL;
                        sync_info.sync = 0;
                    }  
                    char exec_report_buf[BUFSIZE];
                    ssize_t n;
                    while((n = read(sync_info.pipefd, exec_report_buf, sizeof(exec_report_buf)-1)) > 0) {
                        exec_report_buf[n] = '\0';
                    }
                    close(sync_info.pipefd);

                    char* start;
                    char* end;
                    ssize_t length;
                    // status μηνύματος
                    start = strstr(exec_report_buf, "STATUS: ") + strlen("STATUS: ");
                    end = strchr(start, '\n');
                    length = end - start;
                    char status[64];
                    strncpy(status, start, length);
                    status[length] = '\0'; 
                    //details
                    start = strstr(exec_report_buf, "DETAILS: ") + strlen("DETAILS: ");
                    end = strchr(start, '\n');
                    length = end - start;
                    char details[64];
                    strncpy(details, start, length);
                    details[length] = '\0'; 
                    // μετρηση errors
                    int error_count = 0;
                    char* errors_start = strstr(exec_report_buf, "ERRORS:\n");
                    char* report_end = strstr(exec_report_buf, "EXEC_REPORT_END\n");
                    errors_start += strlen("ERRORS:\n");

                    for (char* c = errors_start; c < report_end; ++c) {
                        if (*c == '\n') {
                            error_count++;
                        }
                    }
                    sync_info.error_count = error_count;
                    char log[BUFSIZE];
                    time_t cur_time;
                    time(&cur_time);
                    snprintf(log, BUFSIZE, "%s [%s] [%s] [%d] [%s] [%s] [%s]\n", format_time(cur_time).c_str(), sync_info.source.c_str(), sync_info.target.c_str(), sync_info.pid, sync_info.command.c_str(), status, details);
                    FILE* manager_file = fopen(manager_log, "a");
                    if (manager_file == NULL) {
                        perror("Unable to open file");
                    }
                    fprintf(manager_file, "%s", log);
                    fflush(manager_file);
                    fclose(manager_file);
                    break;
                }
            }

            give_job_to_worker();
        }
        else printf("Child %d ended unexpectedly\n", pid);
    }
}


// προσθήκη στην ουρά και στη λίστα
void push_and_save_info(char* dir_pair, std::string filename, std::string command){
    char source[128], target[128];
    sscanf(dir_pair, "%s %s", source, target);
    std::string source_string(source);
    std::string target_string(target);
    add_pair_info_to_list(source_string, target_string);
    DirPair dp;
    dp.pair = dir_pair;
    if(filename.empty() && command.empty()){ //αν δεν έχουν δωθεί από το Inotify θα ειναι empty
        dp.command = "FULL";
        dp.filename = "ALL"; 
    } else {
        dp.filename = filename;
        dp.command = command;
    }
    DirPairQueue.push(dp);
    give_job_to_worker();
}

void read_config_file(char *config){
    FILE* file = fopen(config, "r");
    if (file == NULL) {
        perror("Unable to open file");
        return;
    }
    FILE* manager_file = fopen(manager_log, "a");
    if (manager_file == NULL) {
        perror("Unable to open file");
        return;
    }
    char dir_pair[1024];
    while (fgets(dir_pair, sizeof(dir_pair), file)) {
        if(dir_pair[strlen(dir_pair) - 1] == '\n') dir_pair[strlen(dir_pair) - 1] = '\0'; //διαχωρισμός των ζευγαρίών
        push_and_save_info(dir_pair, "", ""); 
        time_t cur_time;
        time(&cur_time);
        char source[128], target[128];
        sscanf(dir_pair, "%s %s", source, target);
        char log[BUFSIZE];
        snprintf(log, BUFSIZE, "%s Added directory: %s -> %s\n%s Monitoring started for %s\n", format_time(cur_time).c_str(), source, target,format_time(cur_time).c_str(), source);
        printf("%s",log);
        fprintf(manager_file, "%s", log);
        fflush(manager_file); // fflush για να εκτυπώνεται στο αρχείο το κάθε μήνυμα και να μην περιμένει μεχρι το τέλος του προγράμματος
    }
    fclose(manager_file);
    fclose(file);
}

char *manager_command_response(char* buf){
    char* response = (char*) malloc(BUFSIZE);
    response[0] = '\0';
    char command[100], source[100], target[100];
    command[0] = source[0] = target[0] = '\0';
    char* buf_args = strtok(buf, " ");
    if (buf_args) strcpy(command, buf_args);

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
    FILE* manager_file = fopen(manager_log, "a");
    if (manager_file == NULL) {
        perror("Unable to open file");
    }

    if(strcmp(command, "add") == 0){
        if(found){
            if(pair_info->target == target) {
                if(pair_info->in_queue == 1 || pair_info->active == 1){
                    snprintf(response, BUFSIZE, "%s Already in queue: %s\n",format_time(cur_time).c_str(), source);
                    printf("%s", response);
                    return response;
                }
            } else {
                return NULL; // NULL αν ο source έχει άλλο target
            }
        }
        char dir_pair[BUFSIZE];
        snprintf(dir_pair, sizeof(dir_pair), "%s %s", source, target);
        push_and_save_info(dir_pair, "", "");
        std::string source_string(source);
        std::string target_string(target);
        add_pair_info_to_list(source_string, target_string);
        snprintf(response, BUFSIZE, "%s Added directory: %s -> %s\n%s Monitoring started for %s\n", format_time(cur_time).c_str(), source, target,format_time(cur_time).c_str(), source);
        
        printf("%s", response);
        fprintf(manager_file, "%s", response);
        fflush(manager_file);
    } else if(strcmp(command, "shutdown") == 0){
        flag = 0;
        snprintf(response, BUFSIZE, "%s Shutting down manager...\n%s Waiting for all active workers to finish.\n%s Processing remaining queued tasks.\n",format_time(cur_time).c_str(), format_time(cur_time).c_str(), format_time(cur_time).c_str());
        printf("%s", response);
        for (auto& sync_info : sync_mem_info_store) {
            if (sync_info.wd != -1) { // αν παρακολουθείται
                inotify_rm_watch(inotify_fd, sync_info.wd);
                sync_info.wd = -1;
            }
        }
    } else if(strcmp(command, "status") == 0) {
        if(found){
            if(pair_info->wd != -1) {
                std::string time_trimmed = pair_info->last_sync_formatted.substr(1, pair_info->last_sync_formatted.length() - 2); // αφαιρούνται τα [] από τον χρ΄ονο
                snprintf(response, BUFSIZE, "%s Status requested for %s\nDirectory: %s\nTarget: %s\nLast Sync: %s\nErrors: %d\nStatus: Active\n", format_time(cur_time).c_str(), source, source, pair_info->target.c_str(), time_trimmed.c_str(), pair_info->error_count);
            } else{
                snprintf(response, BUFSIZE, "%s Directory not monitored: %s\n", format_time(cur_time).c_str(), source);
            }
        } else {
            snprintf(response, BUFSIZE, "%s Directory not monitored: %s\n", format_time(cur_time).c_str(), source);
        }
        printf("%s", response);
    } else if(strcmp(command, "cancel") == 0){
        if(!found || pair_info->wd == -1) snprintf(response, BUFSIZE, "%s Directory not monitored: %s\n", format_time(cur_time).c_str(), source);
        else{
            inotify_rm_watch(inotify_fd, pair_info->wd);
            pair_info->wd = -1;
            snprintf(response, BUFSIZE, "%s Monitoring stopped for %s\n", format_time(cur_time).c_str(), source);
            fprintf(manager_file, "%s", response);
            fflush(manager_file);
        }
        printf("%s", response);
    } else if(strcmp(command, "sync") == 0){
        if(found) {
            pair_info->syncmsg = (char*) malloc(BUFSIZE);
            pair_info->sync = 1;
            if(pair_info->active == 1) {
                snprintf(pair_info->syncmsg, BUFSIZE, "%s Sync already in progress %s\n", format_time(cur_time).c_str(), source);
                printf("%s", response);
            }else snprintf(pair_info->syncmsg, BUFSIZE, "%s Syncing directory: %s -> %s\n", format_time(cur_time).c_str(), source, pair_info->target.c_str());
            std::string pair_str = pair_info->source + " " + pair_info->target;
            push_and_save_info((char*)pair_str.c_str(), "", "");
            snprintf(response, BUFSIZE, "x"); // επιστρέφει "x" για να μήν γραφτεί τίποτα μέσα στο pipe στην main και να τυπωθεί αφού ολοκληρωθεί ο συγχρνισμός στην SIGCHLD 
        } else {
            snprintf(response, BUFSIZE, "%s Directory: %s does not exist in sync_info_mem_store\n", format_time(cur_time).c_str(), source);
            printf("%s", response);  
        } 
    }
    fclose(manager_file);
    return response;
}

int main(int argc, char *argv[]) {
    // args handler
    manager_log = NULL;
    char *config_file = NULL;
    
    for(int i = 1; i < argc; i++){
        if(i + 1 < argc){
            if(strcmp(argv[i], "-l") == 0) manager_log = argv[++i];
            else if(strcmp(argv[i], "-c") == 0) config_file = argv[++i];
            else if(strcmp(argv[i], "-n") == 0) worker_limit = atoi(argv[++i]);
        }
    }
    // αρχικοποίηση inotify
    inotify_fd = inotify_init();
    if(inotify_fd < 0){
        perror("inotify");
        exit(1);
    }

    // named pipes

    const char* in = "fss_in";
    const char* out = "fss_out";

    unlink(in);
    unlink(out);

    if(mkfifo(in, 0666) == -1 && errno != EEXIST){
        perror("fss_in");
        exit(6);
    }

    if(mkfifo(out, 0666) == -1 && errno != EEXIST){
        perror("fss_out");
        exit(6);
    }

    // Non-blocking mode
    int in_fd = open("fss_in", O_RDWR | O_NONBLOCK);
    if (in_fd == -1) {
        perror("Opening fss_in");
        exit(1);
    }
    out_fd = open("fss_out", O_RDWR | O_NONBLOCK);
    if (out_fd == -1) {
        perror("Opening fss_out");
        exit(1);
    }
    read_config_file(config_file);

    static struct sigaction act;
    act.sa_handler = sigchld_handler;
    sigemptyset(&act.sa_mask);
    act.sa_flags = SA_RESTART | SA_NOCLDSTOP;
    sigaction(SIGCHLD, &act, NULL);

    // αρχικοποίηση poll
    struct pollfd fds[2];
    fds[0].fd = in_fd;
    fds[0].events = POLLIN;
    fds[0].revents = 0;
    fds[1].fd = inotify_fd;
    fds[1].events = POLLIN;
    fds[1].revents = 0;


    char source[128], target[128];
    char *res = NULL;
    ssize_t nbytes;
    
    while (!done) {

        int ret = poll(fds, 2, -1);
        
        if (fds[0].revents & POLLIN) {
            char pipebuf[BUFSIZE] = {0};
            nbytes = read(in_fd, pipebuf, BUFSIZE);
            if (nbytes > 0) {
                pipebuf[nbytes] = '\0';
                res = manager_command_response(pipebuf);
                if(flag){ // αν shutdown, η απαντηση στελνεται αργοτερα για να έχουν τελειώσει όλοι οι workers
                    if(res != NULL && strcmp(res, "x") != 0){ //ελεγχος του "x" λογω sync
                        nbytes = write(out_fd, res, strlen(res)); // απαντηση στο fss_console
                        if (nbytes < 0) {
                            perror("writing pipe");
                        }
                    } else if(res == NULL) { // περίπτωση προσπάθειας ανάθεσης νέου target σε source
                        nbytes = write(out_fd, "Invalid\n", strlen("Invalid\n"));
                        if (nbytes < 0) {
                            perror("writing pipe2");
                        }
                    }
                }
                free(res);
            }
        }
        
        if (fds[1].revents & POLLIN) {
            char event_buffer[BUFSIZE];
            nbytes = read(inotify_fd, event_buffer, BUFSIZE);
            if (nbytes > 0) {
                for(int i = 0; i < nbytes;){
                    struct inotify_event* event = (struct inotify_event*) &event_buffer[i];
                    for (auto& sync_info : sync_mem_info_store) { 
                        if (sync_info.wd == event->wd) {
                            std::string filename, command;
                            std::string pair_str = sync_info.source + " " + sync_info.target;
                            if(event->mask & IN_MODIFY) command = "MODIFIED";
                            else if(event->mask & IN_CREATE) command = "ADDED";
                            else if(event->mask & IN_DELETE) command = "DELETED";
                            filename = std::string(event->name);
                            push_and_save_info((char*)pair_str.c_str(), filename, command);
                        }
                    }
                    // αυξηση ανα το μέγεθος του αρχείου + το μέγεθος του struct
                    i += event->len + sizeof(struct inotify_event);
                }
            }
        }
        

        if(!flag && DirPairQueue.empty() && activeWorkers == 0){
            done = 1; // αν εκτελείται shutdown και είναι κενή η ουρά με 0 workers
        }

        if (ret == -1) {
            if (errno == EINTR) { // διακόπτει το poll αν έχει σημα sigchld
                continue;
            } else {
                perror("poll");
                break;
            }
        }
    }
    
    if(!flag){ // Ολοκλήρωση του μηνύματος του για shutdown
        char shutdown_msg_manager[BUFSIZE];
        time_t cur_time;
        time(&cur_time);
        strcat(res, format_time(cur_time).c_str());
        strcat(res, " Manager shutdown complete.\n");
        snprintf(shutdown_msg_manager, BUFSIZE, "%s Manager shutdown complete.\n", format_time(cur_time).c_str());
        printf("%s", shutdown_msg_manager);
        char* shutdown_msg = (char*)malloc(BUFSIZE);
        snprintf(shutdown_msg, BUFSIZE, "%s Shutting down manager...\n%s Waiting for all active workers to finish.\n%s Processing remaining queued tasks.\n%s Manager shutdown complete.\n", 
        format_time(cur_time).c_str(), format_time(cur_time).c_str(), format_time(cur_time).c_str(), format_time(cur_time).c_str());
        if((nbytes = write(out_fd, shutdown_msg, strlen(shutdown_msg))) == -1){
            perror("pipe writing1"); 
            exit(2); 
        }
        free(shutdown_msg);
    }
    
    close(inotify_fd);
    close(in_fd);
    close(out_fd);
    return 0;
}