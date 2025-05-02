#include <stdio.h>
#include <cstring>
#include <string.h>
#include <ctime>
#include <string>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/types.h>
#define BUFSIZE 256

int main(int argc, char* argv[]){

    char* console_logfile = NULL;
    for(int i = 1; i < argc; i++){
        if(i + 1 < argc){
            if(strcmp(argv[i], "-l") == 0) console_logfile = argv[++i];
        }
    }
    
    FILE *file = fopen(console_logfile, "a");
    if(file == NULL){
        perror("opening file");
        exit(1);
    }
    int in_fd = open("fss_in", O_RDWR);
    if (in_fd == -1) {
        perror("Opening fss_in");
        exit(1);
    }
    int out_fd = open("fss_out", O_RDWR);
    if (out_fd == -1) {
        perror("Opening fss_out");
        exit(1);
    }

    char *command_buf = NULL;
    size_t size = 0;
    char *command_args;
    char command[BUFSIZE], source[BUFSIZE], target[BUFSIZE];
    int flag = 1, block = 1;
    while(flag){
        printf("> ");
        block = 1;
        if(getline(&command_buf, &size, stdin) != -1){
            command_buf[strcspn(command_buf, "\n")] = '\0';
            char command_to_write[BUFSIZE];
            strcpy(command_to_write, command_buf);

            command[0] = source[0] = target[0] = '\0';
            for(int i = 0; i < 3; i++){
                if(i == 0){
                    command_args = strtok(command_buf, " ");
                    if(command_args == NULL) {
                        printf("Invalid command\n");
                        break;
                    } else strcpy(command, command_args);
                    if (strcmp(command, "shutdown") == 0) {
                        flag = 0;
                        break;
                    } 
                } else if(i == 1){
                    command_args = strtok(NULL, " ");
                    if(command_args == NULL) {
                        printf("Invalid command\n");
                        block = 0;
                        break;
                    } else strcpy(source, command_args);
                } else if(i == 2) {
                    if(strcmp(command, "add") == 0){
                        command_args = strtok(NULL, " ");
                        if(command_args == NULL) {
                            printf("Invalid command\n");
                            block = 0;
                            break;
                        } else strcpy(target, command_args);
                    }
                } else {
                    printf("Invalid command");
                    block = 0;
                    break; 
                }
            }
            if(!block) continue;
            time_t cmd_time;
            time(&cmd_time);
            char formatted[BUFSIZE];
            std::tm* timeinfo = std::localtime(&cmd_time);
            std::strftime(formatted, sizeof(formatted), "[%Y-%m-%d %H:%M:%S]", timeinfo);
            
            char log[200] = "";
            strcat(log, formatted);
            strcat(log, " Command ");
            strcat(log, command);
            if(strcmp(command, "shutdown") != 0){
                strcat(log, " ");
                strcat(log, source);
                if(strcmp(command, "add") == 0){ 
                    strcat(log, " -> ");
                    strcat(log, target);
                }   
            }
            strcat(log, "\n");
            fprintf(file, "%s", log);
            fflush(file); //flush το buffer με το log 

            if (write(in_fd, command_to_write, strlen(command_to_write)) < 0) {
                perror("pipe writing"); 
                exit(2); 
            }
        }

        char manager_res[BUFSIZE];
        ssize_t nbytes = read(out_fd, manager_res, BUFSIZE);
        if(nbytes < 0) {
            perror("reading pipe");
            exit(5);
        } else if(nbytes > 0) {
            manager_res[nbytes] = '\0';
            if(strcmp(manager_res, "Invalid\n") != 0){
                printf("%s", manager_res);
                fprintf(file, "%s", manager_res);
                fflush(file);
            }
        }
    }
    close(in_fd);
    close(out_fd);
    fclose(file);
    return 0;
}