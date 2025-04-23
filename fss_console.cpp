#include <stdio.h>
#include <cstring>
#include <string.h>
#include <ctime>
#include <string>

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
    char *command_buf = NULL;
    size_t size = 0;
    char *command_args;
    char command[100], source[100], target[100];
    int flag = 1;
    while(flag){
        if(getline(&command_buf, &size, stdin) != -1){
            command_buf[strcspn(command_buf, "\n")] = '\0';
            command[0] = source[0] = target[0] = '\0'; //clear previous args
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
                        break;
                    } else strcpy(source, command_args);
                } else if(i == 2) {
                    if(strcmp(command, "add") == 0){
                        command_args = strtok(NULL, " ");
                        if(command_args == NULL) {
                            printf("Invalid command\n");
                            break;
                        } else strcpy(target, command_args);
                    }
                } else {
                    printf("Invalid command");
                    break; 
                }
            }
            time_t cmd_time;
            time(&cmd_time);
            char formatted[100];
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
            fflush(file); //flush buffer with lgo
        }
    }
    fclose(file);
    return 0;
}