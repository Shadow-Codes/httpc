#include "server.h"
#include "http_error_codes.h"
#include "mime.h"
#include "parser.h"
#include <asm-generic/errno-base.h>
#include <asm-generic/errno.h>
#include <asm-generic/socket.h>
#include <bits/time.h>
#include <errno.h>
#include <netdb.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PORT "8080"
#define BACKLOG 10
#define RECV_BUFFER_SIZE 8192

int run_server(void) {
    int setup_status;
    struct addrinfo hints;
    struct addrinfo *servinfo;
    struct sockaddr_storage their_info;
    struct sigaction sa_chld;
    struct sigaction sa_pipe;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    if ((setup_status = getaddrinfo(NULL, PORT, &hints, &servinfo)) != 0) {
        fprintf(stderr, "getaddrinfo: %s\n", gai_strerror(setup_status));
        exit(1);
    }

    int sock_fd = socket(servinfo->ai_family, servinfo->ai_socktype, servinfo->ai_protocol);
    if (sock_fd == -1) {
        fprintf(stderr, "socket: %s\n", strerror(errno));
        exit(1);
    }

    // SO_REUSEADDR works as boolean switch so 1 sets it to on
    int enable_reuse = 1;
    // allows new connection to current port if it is free
    int reuse_status =
        setsockopt(sock_fd, SOL_SOCKET, SO_REUSEADDR, &enable_reuse, sizeof(enable_reuse));
    if (reuse_status == -1) {
        fprintf(stderr, "Server failed to enable reuseable address: %s\n", strerror(errno));
        exit(1);
    }

    if (bind(sock_fd, servinfo->ai_addr, servinfo->ai_addrlen) == -1) {
        fprintf(stderr, "bind: %s\n", strerror(errno));
        exit(1);
    }

    if (listen(sock_fd, BACKLOG) == -1) {
        fprintf(stderr, "listen: %s\n", strerror(errno));
        exit(1);
    }

    sa_chld.sa_handler = sigchld_handler;
    sigemptyset(&sa_chld.sa_mask);
    sa_chld.sa_flags = SA_RESTART;

    if (sigaction(SIGCHLD, &sa_chld, NULL) == -1) {
        fprintf(stderr, "sigaction: %s\n", strerror(errno));
        exit(1);
    }

    /*
    If client starts huge download and pauses/cancels/exits.
    TCP connection from client side is broken.
    send() still tries sending remaining bytes to client.
    Kernel immediately kills child process with SIGPIPE signal.
    Child process doesn't get chance to close socket, file etc.
    */
    sa_pipe.sa_handler = SIG_IGN;
    sigemptyset(&sa_pipe.sa_mask);
    sa_pipe.sa_flags = 0;

    if (sigaction(SIGPIPE, &sa_pipe, NULL) == -1) {
        fprintf(stderr, "sigpipe: %s\n", strerror(errno));
        exit(1);
    }

    printf("server: waiting for connections...\n");

    while (1) {
        socklen_t addr_size = sizeof(their_info);
        int new_fd = accept(sock_fd, (struct sockaddr *)&their_info, &addr_size);
        if (new_fd == -1) {
            fprintf(stderr, "accept: %s\n", strerror(errno));
            continue;
        }

        char recv_buf[RECV_BUFFER_SIZE] = "";
        pid_t pid = fork();

        // fork fails, send 503 (Service Unavailable)
        if (pid == -1) {
            fprintf(stderr, "fork: %s\n", strerror(errno));
            send_error(new_fd, 503);
            close(new_fd);
            continue;
        } else if (pid == 0) { // pid == 0 identifies current process as a child
            close(sock_fd);    // child process doesn't need listener
            struct timeval recv_timeout;
            recv_timeout.tv_sec = 5;  // timeout should not be more than 5 secs
            recv_timeout.tv_usec = 0; // tv_sec and tv_usec are not alternatives, they are added together

            if (setsockopt(new_fd, SOL_SOCKET, SO_RCVTIMEO, &recv_timeout, sizeof(recv_timeout)) == -1) {
                send_error(new_fd, 500);
                fprintf(stderr, "setsockopt failed to set receive timeout: %s\n", strerror(errno));
                close(new_fd);
                exit(1);
            }

            // save start time to keep track of time elapsed
            // can't have 5 secs resetting indefinately after every small data received
            struct timespec start_time;
            if (clock_gettime(CLOCK_MONOTONIC, &start_time) == -1) {
                send_error(new_fd, 500);
                fprintf(stderr, "clock_gettime fail: %s\n", strerror(errno));
                close(new_fd);
                exit(1);
            }

            // receive
            int total = 0;
            while (1) {
                int bytes_received =
                    recv(new_fd, &recv_buf[total], RECV_BUFFER_SIZE - total - 1, 0);
                if (bytes_received == -1) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) {
                        send_error(new_fd, 408);
                        fprintf(stderr, "Request timeout\n");
                        close(new_fd);
                        exit(0);
                    } else {
                        fprintf(stderr, "receive: %s\n", strerror(errno));
                        close(new_fd);
                        exit(1);
                    }
                } else if (bytes_received == 0) {
                    printf("Client Disconnected\n");
                    close(new_fd);
                    exit(0);
                } else {
                    total += bytes_received;
                    recv_buf[total] = '\0';
                    if (strstr(recv_buf, "\r\n\r\n")) {
                        break;
                    } else if (total == RECV_BUFFER_SIZE - 1) {
                        send_error(new_fd, 431);
                        close(new_fd);
                        exit(1);
                    } else {
                        struct timespec curr_time;
                        if (clock_gettime(CLOCK_MONOTONIC, &curr_time) == -1) {
                            send_error(new_fd, 500);
                            fprintf(stderr, "clock_gettime fail: %s\n", strerror(errno));
                            close(new_fd);
                            exit(1);
                        }

                        /*
                        convert both times to milliseconds and calculate time elapsed
                        compare with 5 sec timeout
                        */
                        int64_t curr_ms = (int64_t)curr_time.tv_sec * 1000 + curr_time.tv_nsec / 1000000;
                        int64_t start_ms = (int64_t)start_time.tv_sec * 1000 + start_time.tv_nsec / 1000000;
                        int64_t elapsed_time_in_ms = curr_ms - start_ms;
                        int64_t remaining_time_in_ms = 5000 - elapsed_time_in_ms;

                        if (elapsed_time_in_ms >= 5000) {
                            send_error(new_fd, 408);
                            fprintf(stderr, "Request timeout\n");
                            close(new_fd);
                            exit(0);
                        } else {
                            // update timeval recv_timeout struct
                            recv_timeout.tv_sec = (remaining_time_in_ms / 1000);
                            recv_timeout.tv_usec = ((remaining_time_in_ms % 1000) * 1000);

                            if (setsockopt(new_fd, SOL_SOCKET, SO_RCVTIMEO, &recv_timeout, sizeof(recv_timeout)) == -1) {
                                send_error(new_fd, 500);
                                fprintf(stderr, "setsockopt failed to set receive timeout: %s\n", strerror(errno));
                                close(new_fd);
                                exit(1);
                            }
                        }
                    }
                }
            }
        } else if (pid > 0) { // pid > 0 is returned to parent for newly created child
            // parent doesn't need child's socket descriptor
            close(new_fd);
            continue;
        }

        http_request_t current_request;
        int status_code = parse_request(recv_buf, &current_request);
        if (status_code != 0) {
            send_error(new_fd, status_code == -1 ? 400 : status_code);
            fprintf(stderr, "Parser failed!\n");
            close(new_fd);
            exit(1);
        }
        fileinfo_t curr_file;
        size_t filepath_size = sizeof(current_request.request_target) + 32;
        char filepath[filepath_size];

        // call helper to build filepath as per request
        int filepath_status = build_filepath(&current_request, filepath, filepath_size);
        if (filepath_status != 0) {
            send_error(new_fd, filepath_status);
            close(new_fd);
            exit(1);
        }

        // send
        int file_status = get_fileinfo(filepath, &curr_file);
        if (file_status != 0) {
            send_error(new_fd, file_status);
            close(new_fd);
            exit(1);
        }
        char extension[MAX_EXTENSION];
        get_extension(filepath, extension);
        send_valid_response(new_fd, &curr_file, extension);

        close(new_fd);
        exit(0);
    }
    close(sock_fd);
    freeaddrinfo(servinfo);
    return 0;
}

void sigchld_handler(int signum) {
    (void)signum;

    /*
    waitpid() runs asynchronously right inside parent process
    waitpid() call can silently overwrite errno
    */
    int saved_errno = errno;

    while (waitpid(-1, NULL, WNOHANG) > 0)
        ;

    errno = saved_errno;
}

int build_filepath(http_request_t *current_request, char *filepath, size_t filepath_size) {
    char *allowed_directory = "public/";
    char *abs_allowed_directory = realpath(allowed_directory, NULL);
    if (abs_allowed_directory == NULL) {
        if (errno == ENOENT) {
            return 404;
        } else {
            return 403;
        }
    }
    size_t abs_allowed_directory_len = strlen(abs_allowed_directory);
    char last_char = '\0';
    if (strlen(current_request->request_target) > 0) {
        last_char = current_request->request_target[strlen(current_request->request_target) - 1];
    }

    if (strcmp(current_request->request_target, "/") == 0) {
        snprintf(filepath, filepath_size, "%s%s", allowed_directory, "index.html");
    } else if (last_char == '/') {
        snprintf(filepath, filepath_size, "%s%sindex.html", allowed_directory,
                 current_request->request_target);
    } else {
        snprintf(filepath, filepath_size, "%s%s", allowed_directory,
                 current_request->request_target);
    }

    char *absolute_path = realpath(filepath, NULL);
    if (absolute_path == NULL) {
        if (errno == ENOENT) {
            free(abs_allowed_directory);
            return 404;
        } else {
            free(abs_allowed_directory);
            return 403;
        }
    }

    if (strncmp(absolute_path, abs_allowed_directory, abs_allowed_directory_len) != 0) {
        free(abs_allowed_directory);
        free(absolute_path);
        return 403;
    }

    if (absolute_path[abs_allowed_directory_len] != '/') {
        free(abs_allowed_directory);
        free(absolute_path);
        return 403;
    }

    free(abs_allowed_directory);
    free(absolute_path);
    return 0;
};

int get_fileinfo(char *filepath, fileinfo_t *curr_file) {
    FILE *read_ptr;

    read_ptr = fopen(filepath, "rb");
    if (read_ptr == NULL) {
        int err = errno;
        fprintf(stderr, "Error opening file for reading: %s\n", strerror(err));
        if (err == ENOENT)
            return 404;
        if (err == EACCES)
            return 403;
        return 500;
    }

    int fd = fileno(read_ptr);
    if (fd == -1) {
        fclose(read_ptr);
        fprintf(stderr, "Failed to get file discriptor: %s\n", strerror(errno));
        return 500;
    }

    struct stat file_info;
    if (fstat(fd, &file_info) == -1) {
        fclose(read_ptr);
        fprintf(stderr, "Error executing fstat: %s\n", strerror(errno));
        return 500;
    }

    if (!S_ISREG(file_info.st_mode)) {
        fclose(read_ptr);
        return 404;
    }

    curr_file->length = file_info.st_size;
    curr_file->file_handler = read_ptr;

    return 0;
}

void send_valid_response(int new_fd, fileinfo_t *curr_file, char *extension) {
    char response_headers[512];

    snprintf(response_headers, 512,
             "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: "
             "%zu\r\n\r\n",
             get_content_type(get_mimetype(extension)), curr_file->length);
    ssize_t send_status = send(new_fd, response_headers, strlen(response_headers), 0);

    if (send_status == -1) {
        fprintf(stderr, "%s\n", strerror(errno));
        fclose(curr_file->file_handler);
        close(new_fd);
        exit(1);
    } else if (send_status > 0) {
        printf("Response sent: %zd bytes\n", send_status);
    }

    printf("Sending Requested File...\n");
    char chunk_buf[8192];
    size_t file_sent = 0;
    while (file_sent < curr_file->length) {
        size_t chunk_len = fread(chunk_buf, 1, 8192, curr_file->file_handler);
        if (chunk_len == 0) {
            break;
        }
        size_t chunk_sent = 0;
        while (chunk_sent != chunk_len) {
            ssize_t chunk_status = send(new_fd, chunk_buf + chunk_sent, chunk_len - chunk_sent, 0);
            if (chunk_status == -1) {
                fprintf(stderr, "%s\n", strerror(errno));
                fclose(curr_file->file_handler);
                close(new_fd);
                exit(1);
            } else if (chunk_status > 0) {
                chunk_sent += chunk_status;
            }
        }
        file_sent += chunk_len;
    }

    if (file_sent != curr_file->length) {
        fprintf(stderr, "File sent is incomplete\nActual size: %zu\nSent size: %zu\n",
                curr_file->length, file_sent);
    }

    fclose(curr_file->file_handler);
}

void send_error(int new_fd, int code) {
    char response_buf[512];
    const char *phrase = get_reason_phrase(code);

    snprintf(response_buf, 512,
             "HTTP/1.1 %d %s\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: "
             "%zu\r\nConnection: "
             "close\r\n\r\n%s",
             code, phrase, strlen(phrase), phrase);

    send(new_fd, response_buf, strlen(response_buf), 0);
}

const char *get_reason_phrase(int code) {
    for (size_t i = 0; i < registry_len; i++) {
        if (code_registry[i].code == code) {
            return code_registry[i].phrase;
        }
    }
    return "Error";
}
