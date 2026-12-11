#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <stdlib.h>
#include <unistd.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#include "api.h"
#include "parser.h"
#include "filesystem.h"
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/stat.h> 
#include <sys/types.h>
static int  r_fd_req  = -1; //assume-se q o fd nao está aberto
static int  r_fd_resp = -1;
static char r_req_pipe_path[MAX_PATH_SIZE];
static char r_resp_pipe_path[MAX_PATH_SIZE];

static void sigusr1_handler(int sig){
    (void ) sig;
    static const char msg[]= "Erro: a reserva excedeu o tempo máximo e as VMs foram terminadas pelo servidor.\n" ;
    ssize_t w= write(STDERR_FILENO, msg, sizeof(msg)-1);
    (void ) w;
    cloudIst_disconnect();
    _exit(EXIT_FAILURE);
}

void pretty_print_cloud_specs(size_t num_servers, size_t ram, size_t disk, double cpus) {
    printf("╔══════════════════════════════════════════╗\n");
    printf("║         CloudIST - Connected!            ║\n");
    printf("╠══════════════════════════════════════════╣\n");
    printf("║                                          ║\n");
    printf("║  Servers       : %-24zu║\n", num_servers);
    printf("║  RAM / Server  : %-24zu║\n", ram);
    printf("║  Disk / Server : %-24zu║\n", disk);
    printf("║  CPUs / Server : %-24.2f║\n", cpus);
    printf("║                                          ║\n");
    printf("╚══════════════════════════════════════════╝\n");
    printf("\n");
}

char *convert_vm_state_to_string(VMState state) {
    switch (state) {
        case VM_STATE_RESERVED:   return "RESERVED";
        case VM_STATE_RUNNING:    return "RUNNING";
        case VM_STATE_TERMINATED: return "TERMINATED";
        default:                  return "UNKNOWN";
    }
}

void print_vm(char * vm_id, char * vm_type_id, size_t server_id, char vm_state) {
    printf("VM ID : %s | VM Type: %s | Server ID: %zu | State: %s\n",
                vm_id,
                vm_type_id,
                server_id,
                convert_vm_state_to_string((VMState) vm_state));
}

int cloudIst_connect(char const* req_pipe_path, char const* resp_pipe_path, char const* server_pipe_path, unsigned int client_id) {
    
    (void) req_pipe_path;
    (void) resp_pipe_path;
    (void) server_pipe_path;
    (void) client_id;


/* 1º CRIAR 2 FIFOS DE REQUEST E RESPOSTA (so criar, fazer as coisas la em baixo)*/    

    unlink(req_pipe_path);
	/* fazer o FIFO de REQUEST */
	if( mkfifo(req_pipe_path, 0666) ==-1){
		if(errno !=EEXIST){
			printf("Could not create FIFO file\n"); // se o FIFO ja existir da -1
			return 1;
		}
	}

    unlink(resp_pipe_path);
    /* fazer o FIFO de RESPONSE */
	if( mkfifo(resp_pipe_path, 0666) ==-1){
		if(errno !=EEXIST){
			printf("Could not create FIFO file\n"); // se o FIFO ja existir da -1
			return 1;
		}
	}

/* 2º ABRIR O FIFO DE REGISTO QUE VEM DO SERVER*/
    int fd_server = open(server_pipe_path, O_WRONLY);
    if(fd_server==-1) return 1;
    
    if (signal(SIGUSR1, sigusr1_handler) == SIG_ERR) {
        exit(EXIT_FAILURE);
    }

	char opcode=CONNECT;
	char requestPipe[40] = {0};
    strncpy(requestPipe, req_pipe_path, sizeof(requestPipe) - 1);
	char responsePipe[40] = {0};
    strncpy(responsePipe, resp_pipe_path, sizeof(responsePipe) - 1);

    char buffer[sizeof(opcode)+sizeof(requestPipe)+sizeof(responsePipe)+sizeof(unsigned int)+sizeof(pid_t)];
    size_t offset=0;

    memcpy(buffer+offset, &opcode, sizeof(opcode));
    offset+=sizeof(opcode);
    memcpy(buffer+offset, requestPipe, sizeof(requestPipe));
    offset+=sizeof(requestPipe);
    memcpy(buffer+offset, responsePipe, sizeof(responsePipe));
    offset+=sizeof(responsePipe);
    memcpy(buffer+offset, &client_id, sizeof(client_id));
    offset+=sizeof(client_id);
    pid_t pid = getpid();
    memcpy(buffer+offset, &pid, sizeof(pid));
    offset+=sizeof(pid);

    while(1){
        write(fd_server,buffer, offset);
		break;
    }
    close(fd_server);

/* FUNCIONALIDADE DOS FIFOS DE REQUEST E RESPONSE*/
    int fd_req = open(req_pipe_path, O_WRONLY);
    if (fd_req == -1) return 1;
    /** aqui nesta zona faço o que eu quero que o FIFO escreva para mandar o request ao servidor
     * 
     * write(qq coisa)
     * close(fd_req)
     */

    int fd_resp = open(resp_pipe_path, O_RDONLY);
    if (fd_resp == -1) return 1;

    size_t num_servers = 0, ram = 0, disk = 0;
    double cpus = 0.0;
    char result=0;

    if(read(fd_resp, &result, sizeof(result))<=0 || result!=0){
        return 1;
    }
    read(fd_resp, &num_servers, sizeof(num_servers));
    read(fd_resp, &ram, sizeof(ram));
    read(fd_resp, &disk, sizeof(disk));
    read(fd_resp, &cpus, sizeof(cpus));

    r_fd_req=fd_req;
    r_fd_resp=fd_resp;
    strncpy(r_req_pipe_path, req_pipe_path, sizeof(r_req_pipe_path));
    strncpy(r_resp_pipe_path, resp_pipe_path, sizeof(r_resp_pipe_path));

    //Print server's specifications to stdout
    pretty_print_cloud_specs(num_servers, ram, disk, cpus);
    return 0;
}


int cloudIst_disconnect(void){
    if(r_fd_req == -1) return 1;
    if(r_fd_resp ==-1 )return 1;

    char opcode = DISCONNECT;
    ssize_t n = write(r_fd_req, &opcode, sizeof(opcode));

    close(r_fd_resp);
    close(r_fd_req);
    r_fd_req=r_fd_resp=-1;
    unlink(r_req_pipe_path);
    unlink(r_resp_pipe_path);

    if(n==1){
        return 0;
    }
    else
        return 1;

}

int cloudIst_define(VMType vm_type) {
    //send define command to the server (through the request pipe) and wait for the response (through the response pipe)

    (void) vm_type;
    char result;

    if(r_fd_req == -1) return 1;

    char opcode=DEFINE;

    char buffer[sizeof(opcode)+sizeof(vm_type.id)+sizeof(vm_type.input_folder)+sizeof(vm_type.exec_path)+sizeof(vm_type.required.ram)
    +sizeof(vm_type.required.disk)+sizeof(vm_type.required.cpu)];

    size_t offset=0;

    memcpy(buffer+offset, &opcode, sizeof(opcode));
    offset+=sizeof(opcode);
    memcpy(buffer+offset, &vm_type.id, sizeof(vm_type.id));
    offset+=sizeof(vm_type.id);
    memcpy(buffer+offset, vm_type.input_folder, sizeof(vm_type.input_folder));
    offset+=sizeof(vm_type.input_folder);
    memcpy(buffer+offset, vm_type.exec_path, sizeof(vm_type.exec_path));
    offset+=sizeof(vm_type.exec_path);
    memcpy(buffer+offset, &vm_type.required.ram, sizeof(vm_type.required.ram));
    offset+=sizeof(vm_type.required.ram);
    memcpy(buffer+offset, &vm_type.required.disk, sizeof(vm_type.required.disk));
    offset+=sizeof(vm_type.required.disk);
    memcpy(buffer+offset, &vm_type.required.cpu, sizeof(vm_type.required.cpu));
    offset+=sizeof(vm_type.required.cpu);

    ssize_t w = write(r_fd_req, buffer, offset);
    if (w != (ssize_t) offset) return 1;

    ssize_t r = read(r_fd_resp, &result, sizeof(result));
    if (r != 1) return 1; 

    if(result == 0){
        return 0;
    }
    else 
        return 1;
}

int cloudIst_reserve(Reservation reservation) {
    (void) reservation;

    if(r_fd_req==-1) return 1;

    char opcode=RESERVE;
    char result;
 
    char buffer[sizeof(opcode)+sizeof(reservation.id)+sizeof(reservation.timeout)+sizeof(reservation.items_count)+reservation.items_count*
    (sizeof(reservation.items[0].vm_type_id)+sizeof(reservation.items[0].amount)+sizeof(reservation.items[0].server_id))];

    memset(buffer, 0, sizeof(buffer));
    size_t offset=0;

    memcpy(buffer+offset, &opcode, sizeof(opcode));
    offset+=sizeof(opcode);
    memcpy(buffer+offset, reservation.id, sizeof(reservation.id));
    offset+=sizeof(reservation.id);
    memcpy(buffer+offset, &reservation.timeout, sizeof(reservation.timeout));
    offset+=sizeof(reservation.timeout);
    memcpy(buffer+offset, &reservation.items_count, sizeof(reservation.items_count));
    offset+=sizeof(reservation.items_count);

    for(size_t i=0; i<reservation.items_count; i++){
        memcpy(buffer+offset, reservation.items[i].vm_type_id, sizeof(reservation.items[i].vm_type_id));
        offset+=sizeof(reservation.items[i].vm_type_id);
        memcpy(buffer+offset, &reservation.items[i].amount, sizeof(reservation.items[i].amount));
        offset+=sizeof(reservation.items[i].amount);
        memcpy(buffer+offset, &reservation.items[i].server_id, sizeof(reservation.items[i].server_id));
        offset+=sizeof(reservation.items[i].server_id);
    }

    ssize_t w = write_all(r_fd_req, buffer, offset);
    if (w==-1) return 1;
    
    ssize_t r = read_all(r_fd_resp, &result, sizeof(result));
    if (r!=1) return 1;

    if(result==0) return 0;
    else return 1;
}

int cloudIst_run(char *reservation_id) {
    if (r_fd_req == -1 || r_fd_resp == -1) return 1;

    char opcode = EXE;
    char result;
    
    char buffer[sizeof(opcode) + MAX_STRING_SIZE];   
    memset(buffer, 0, sizeof(buffer));
    
    size_t offset=0;

    memcpy(buffer + offset, &opcode, sizeof(opcode));
    offset+=sizeof(opcode);

    strncpy(buffer+offset, reservation_id, MAX_STRING_SIZE-1);
    offset+=MAX_STRING_SIZE;

    ssize_t w = write_all(r_fd_req, buffer, offset);
    if (w==-1) return 1;
    
    ssize_t r = read_all(r_fd_resp, &result, sizeof(result));
    if (r!=1) return 1;

    if(result==0) return 0;
    else return 1;
}

int cloudIst_list_vms() {
    if (r_fd_req == -1 || r_fd_resp == -1) return 1;

    char opcode = LIST;
    if (write_all(r_fd_req, &opcode, sizeof(opcode)) == -1) return 1;

    char result;    
    if (read(r_fd_resp, &result, sizeof(result)) != 1 || result != 0) return 1;

    size_t num_vms;
    if (read(r_fd_resp, &num_vms, sizeof(num_vms)) != (ssize_t) sizeof(num_vms)) return 1;

    for (size_t i = 0; i < num_vms; i++) {
        char vm_id[MAX_VM_ID_STRING];
        char vm_type_id[MAX_STRING_SIZE];
        int client_id;
        size_t server_id;
        char vm_state;

        if (read(r_fd_resp, vm_id, sizeof(vm_id)) != (ssize_t) sizeof(vm_id)) return 1;
        if (read(r_fd_resp, vm_type_id, sizeof(vm_type_id)) != (ssize_t) sizeof(vm_type_id)) return 1;
        if (read(r_fd_resp, &client_id, sizeof(client_id)) != (ssize_t) sizeof(client_id)) return 1;
        if (read(r_fd_resp, &server_id, sizeof(server_id)) != (ssize_t) sizeof(server_id)) return 1;
        if (read(r_fd_resp, &vm_state, sizeof(vm_state)) != 1) return 1;
        print_vm(vm_id, vm_type_id, server_id, vm_state);

    }
    
    return 0;
}


int send_command(ParsedCommand *cmd) {

    switch (cmd->type) {
        case CMD_DEFINE:
            if (cloudIst_define(cmd->data.vmtype)) {
                fprintf(stderr, "Error defining VM type %s\n", cmd->data.vmtype.id);
            } else {
                fprintf(stdout, "Defined VM %s\n", cmd->data.vmtype.id);
            }
            break;

        case CMD_RESERVE:
            if (cloudIst_reserve(cmd->data.reservation)) {
                fprintf(stderr, "Error making reservation %s\n", cmd->data.reservation.id);
            } else {
                fprintf(stdout, "Reserved %s\n", cmd->data.reservation.id);
            }
            break;

        case CMD_EXECUTE:
            if (cloudIst_run(cmd->data.id)) {
                fprintf(stderr, "Failed to execute reservation %s.\n", cmd->data.id);
            } else {
                printf("Running reservation %s\n", cmd->data.id);
            }
            break;

        case CMD_LIST:
            if (cloudIst_list_vms()) {
                fprintf(stderr, "Failed to list VMs.\n");
            }
            break;

        case CMD_WAIT:
            if (cmd->data.delay > 0) {
                printf("Waiting...\n");
                struct timespec delay = {
                    .tv_sec = (time_t)(cmd->data.delay / 1000U),
                    .tv_nsec = (long)(cmd->data.delay % 1000U) * 1000000L
                };
                nanosleep(&delay, NULL);
            }
            break;
            
        case CMD_EMPTY:
            break;

        case CMD_HELP: 
            break;

        case CMD_INVALID:
            return 1;

        case EOC:
            return 1;

    }

    return 0;
}