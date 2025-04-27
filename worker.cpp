#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>

#define BUFFER_SIZE 4096

void Add_Error(char* buf, char* error, char* filename){
    strcat(buf, "- File ");
    strcat(buf, filename);
    strcat(buf, ": ");
    strcat(buf, error);
    strcat(buf, "\n");
}

int main(int argc, char *argv[]) {
    if (argc != 5) {
        return 1;
    }

    int flag, copied = 0, skipped = 0, status_cntr = 0;
    char* directory1 = argv[1];
    char* directory2 = argv[2];
    char* filename = argv[3];
    char* operation = argv[4];
    
    char buffer[BUFFER_SIZE];
    char full_dir1[1024];
    char full_dir2[1024];
    char err_buffer[BUFFER_SIZE] = "";
    char err_buf_inotify[BUFFER_SIZE] = "";
    DIR *dir1, *dir2;
    struct dirent *entry;

    dir1 = opendir(directory1);
    if(dir1 == NULL){
        perror("dir1 doesnt exist");
        closedir(dir1);
    }

    dir2 = opendir(directory2);
    if (dir2 == NULL) {
        // Create dir if doesnt exist
        if (mkdir(directory2, 0755) == 0) {
            printf("Directory '%s' created successfully.\n", directory2);
        } else {
            perror("Error creating directory");
            exit(1);
        }
    }
    int file1, file2;
    ssize_t bRead, bWritten;
    if(strcmp(filename, "ALL") == 0 && strcmp(operation,"FULL") == 0){
        while ((entry = readdir(dir1)) != NULL) {
            if (entry->d_type != DT_REG) continue; // check if regular file 

            snprintf(full_dir1, sizeof(full_dir1), "%s/%s", directory1, entry->d_name);
            snprintf(full_dir2, sizeof(full_dir2), "%s/%s", directory2, entry->d_name);
            
            file1 = open(full_dir1, O_RDONLY);
            if (file1 == -1) {
                Add_Error(err_buffer, strerror(errno), entry->d_name);
                printf("Error: %s\n", strerror(errno));
                skipped++;
                continue;
            }
            file2 = open(full_dir2, O_CREAT | O_WRONLY | O_TRUNC, 0644);
            if(file2 == -1){
                Add_Error(err_buffer, strerror(errno), entry->d_name);
                printf("Error: %s\n", strerror(errno));
                skipped++;
                continue;
            }

            while ((bRead = read(file1, buffer, BUFFER_SIZE)) > 0) {
                bWritten = write(file2, buffer, bRead);
                if (bWritten != bRead) {
                    perror("Error writing bytes!");
                    close(file1);
                    close(file2);
                    return 1; 
                }
            }

            close(file1);
            close(file2);
            copied++;
        }
        closedir(dir1);
        closedir(dir2);
    } else if(strcmp(operation, "DELETED") == 0){
        snprintf(full_dir2, sizeof(full_dir2), "%s/%s", directory2, filename);
        if (unlink(full_dir2) == -1) { // *** Maybe add open close to file to see if it exists
            Add_Error(err_buffer, strerror(errno), filename);
            printf("Error: %s\n", strerror(errno));
            snprintf(err_buf_inotify, BUFFER_SIZE, "%s", strerror(errno));
            skipped++;
        }
        closedir(dir2);
    } else if(strcmp(operation, "ADDED") == 0 || strcmp(operation, "MODIFIED") == 0){ // same actions for both
        snprintf(full_dir1, sizeof(full_dir1), "%s/%s", directory1, filename);
        snprintf(full_dir2, sizeof(full_dir2), "%s/%s", directory2, filename);

        flag = 0;
        file1 = open(full_dir1, O_RDONLY);
        
        if (file1 == -1) {
            Add_Error(err_buffer, strerror(errno), filename);
            printf("Error: %s\n", strerror(errno));
            snprintf(err_buf_inotify, BUFFER_SIZE, "%s", strerror(errno));
            skipped++;
            flag = 1;
        }
        if(!flag){ // if file doesnt exist in source folder doesnt create or check for the file inthe target folder
            file2 = open(full_dir2, O_CREAT | O_WRONLY | O_TRUNC, 0644);
            if(file2 == -1){
                Add_Error(err_buffer, strerror(errno), filename);
                printf("Error: %s\n", strerror(errno));
                snprintf(err_buf_inotify, BUFFER_SIZE, "%s", strerror(errno));
                skipped++;
                flag = 1;
            }
        }
        if(!flag){ // file not written if error in open
            while ((bRead = read(file1, buffer, BUFFER_SIZE)) > 0) {
                bWritten = write(file2, buffer, bRead);
                if (bWritten != bRead) {
                    perror("Error writing bytes!");
                    close(file1);
                    close(file2);
                    return 1;
                }
            }
            copied++;
        }
    }
    

    // STATUS
    const char* status;
    if(skipped >= 0 && copied == 0){
        status = "ERROR";
    } else if( skipped > 0 && copied > 0){
        status = "PARTIAL";
    } else {
        status = "SUCCESS";
    }

    // Details
    char copiedC[10];
    char skippedC[10];
    char details_buf[512];
    if(strcmp(operation, "FULL") != 0){
        if(strcmp(err_buf_inotify, "") == 0) snprintf(details_buf, 512, "File: %s", filename); 
        else {
            snprintf(details_buf, 512, "File: %s - ", filename);
            strcat(details_buf, err_buf_inotify);
        }
    } else {
        sprintf(copiedC, "%d", copied);
        sprintf(skippedC, "%d", skipped);
        strncat(details_buf, copiedC, 1);
        strcat(details_buf, " files copied");
        if(skipped > 0) {
            strncat(details_buf, skippedC, 1);
            strcat(details_buf, " , skipped");
        }
    }

    printf("EXEC_REPORT_START\nSTATUS: %s\nDETAILS: %s\nERRORS:\n%sEXEC_REPORT_END\n", status,details_buf, err_buffer);
    return 0;
}