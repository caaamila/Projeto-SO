#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include "parser.h"
#include "datacenter.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <errno.h>
#include <sys/types.h>
#include <string.h>
#include <pthread.h>
#include <signal.h>

char global_register_pipe_path[MAX_STRING_SIZE];
int fd_global;

//o scandir faz malloc ent temos q fazer free
// o sccandir cria as struct dirent 
// ele lê a diretoria, aloca memória para cada entrada e entrega no fim
// o scandir devolve o numero de ficheiros q obedece ao filtro 

//  struct dirent {
//               ino_t          d_ino;       /* Inode number */
//               off_t          d_off;       /* Not an offset; see below */
//               unsigned short d_reclen;    /* Length of this record */
//               unsigned char  d_type;      /* Type of file; not supported by all filesystem types */
//               char           d_name[256]; /* Null-terminated filename */
//  };

////////////////////////////////novo
typedef struct { 
	DataCenter *dc; 
	struct dirent **files; 
	int n; 
	int next;
    const char *dir; 
	pthread_mutex_t m; 
} Work;


/*pedido de inicio de sessao - infos necessarias*/
/*client <id_do_cliente> <nome_FIFO_request> <nome_FIFO_response>
<nome_do_FIFO_de_registo> [ficheiro_input]*/
typedef struct{
	char requestPipe[MAX_STRING_SIZE];
	char responsePipe[MAX_STRING_SIZE];
	unsigned int client_id;
	pid_t client_pid;
} Task;

/*as seguintes informaçoes sao o buffer:*/
Task *taskQueue;
size_t taskCount=0, constptr=0, prodptr=0;
pthread_mutex_t mutex;
pthread_cond_t podeProd, podeCons;
size_t N;

void executa_comandos(DataCenter *dc, Task *task) {
		//flag para dizer se ja reservou pq so se pode fazer uma reserva por sessão
		size_t ja_reservou=0;
		int fd_req= open(task->requestPipe, O_RDONLY);
		if(fd_req==-1) return ;

		int fd_resp = open(task->responsePipe, O_WRONLY);
		if(fd_resp==-1){
			close(fd_req);
			return;		
		}

		char my_res_id[MAX_STRING_SIZE];

		char opcode;
		char result=0;
		size_t num_servers=dc->num_servers;
		size_t ram=dc->servers[0].total.ram;
		size_t disk=dc->servers[0].total.disk;
		double cpu=dc->servers[0].total.cpu;

		char buffer[sizeof(result)+sizeof(num_servers)+sizeof(ram)+sizeof(disk)+sizeof(cpu)];

		size_t offset= 0;

		memcpy(buffer+offset, &result, sizeof(result));
		offset += sizeof(result);
		memcpy(buffer+offset, &num_servers, sizeof(num_servers));
		offset += sizeof(num_servers);
		memcpy(buffer+offset, &ram, sizeof(ram));
		offset += sizeof(ram);
		memcpy(buffer+offset, &disk, sizeof(disk));
		offset += sizeof(disk);
		memcpy(buffer+offset, &cpu, sizeof(cpu));
		offset += sizeof(cpu);

		write(fd_resp, buffer, offset);

		int client_ativo=1;
		while(client_ativo){
			ssize_t opcode_operacao = read(fd_req, &opcode, sizeof(opcode));

			if(opcode_operacao<=0){
				client_ativo=0;
				break;
			}

			switch (opcode)
			{
			/*DISCONNECT */
			case 2:
				client_ativo=0;
				break;

			/*DEFINE*/
			case 3: {
				VMType vm_type;
				//inicializa tudo a 0 na struct
				memset(&vm_type, 0, sizeof(vm_type));

				read(fd_req, &vm_type.id, sizeof(vm_type.id));
				read(fd_req, &vm_type.input_folder, sizeof(vm_type.input_folder));
				read(fd_req, &vm_type.exec_path, sizeof(vm_type.exec_path));
				read(fd_req, &vm_type.required.ram, sizeof(vm_type.required.ram));
				read(fd_req, &vm_type.required.disk, sizeof(vm_type.required.disk));
				read(fd_req, &vm_type.required.cpu, sizeof(vm_type.required.cpu));

				if(datacenter_define_VM(dc, &vm_type)==0){
					result=0;
				}
				else
					result =1;

				if (write(fd_resp, &result, 1) != 1) {
        			client_ativo = 0;
    			}
				break;
			}
			/*RESERVE*/	
			case 4: {
				Reservation reservation;

				memset(&reservation, 0, sizeof(reservation));

				read(fd_req, &reservation.id, sizeof(reservation.id));
				read(fd_req, &reservation.timeout, sizeof(reservation.timeout));
				read(fd_req, &reservation.items_count, sizeof(reservation.items_count));
				for(size_t i=0; i<reservation.items_count; i++){
					read(fd_req, &reservation.items[i].vm_type_id, sizeof(reservation.items[i].vm_type_id));
					read(fd_req, &reservation.items[i].amount, sizeof(reservation.items[i].amount));
					read(fd_req, &reservation.items[i].server_id, sizeof(reservation.items[i].server_id));
				}

				reservation.client_id=task->client_id;
				reservation.client_pid = task->client_pid;

				// impede que seja feita mais que uma reserva por sessão de client
				if(ja_reservou==0 && datacenter_reserve(dc, &reservation)==0){
					result=0;
					ja_reservou=1;
					memcpy(my_res_id, reservation.id, sizeof(my_res_id));
				}
				else result=1;

				if(write(fd_resp, &result , 1)!=1){
					client_ativo=0;
				}
				break;
			}
			/*RUN*/
			case 5: {
				char res_id[MAX_STRING_SIZE] = {0};

				if (read(fd_req, res_id, sizeof(res_id)) != (ssize_t) sizeof(res_id)) {
					client_ativo = 0;
					break;
				}

				result = (datacenter_execute(dc, res_id) == 0) ? 0 : 1;

				if (write(fd_resp, &result, 1) != 1) client_ativo = 0;
				
				break;
			}

			/*LIST*/
			case 6: {
				/*n se lê nada pq o opcode é lido la em cima
				e entao nao ha mais nada a ler do pedido do cliente*/
				size_t num_vms=0;
				VMList *vmlist= datacenter_list_snapshot(dc, &num_vms);

				if(vmlist==NULL){
					result=1;
					if(write(fd_resp, &result, 1)!=1) client_ativo=0;
					break;
				}

				result = 0;
				write_all(fd_resp, &result, 1);
				/*total do numero de vms*/
				write_all(fd_resp, &num_vms, sizeof(num_vms));

				for (size_t i = 0; i <num_vms ; i++) {
					write(fd_resp, vmlist[i].vm_id, sizeof(vmlist[i].vm_id));
					write(fd_resp,vmlist[i].vm_type_id, sizeof(vmlist[i].vm_type_id));
					write(fd_resp, &vmlist[i].client_id, sizeof(vmlist[i].client_id));
					write(fd_resp, &vmlist[i].server_id, sizeof(vmlist[i].server_id));
					write(fd_resp, &vmlist[i].state, sizeof(vmlist[i].state));
				}
				free(vmlist);
				break;
			}

			default:
				client_ativo=0;
				break;
			}

		}
		if(ja_reservou==1){
			delete_vm_pending( dc, my_res_id, task->client_id);
		}
		close(fd_req);
		close(fd_resp);
		return;
}

/*produtor anfitriã - mete pedidos no buffer*/
void enviar(Task task){
	pthread_mutex_lock(&mutex);
		while(taskCount==N) pthread_cond_wait(&podeProd, &mutex);
		taskQueue[prodptr]=task;
		prodptr=(prodptr+1)% N;
		taskCount++;
	pthread_cond_signal(&podeCons);	
	pthread_mutex_unlock(&mutex);
}

/*consumidores trabalhadores - tira pedidos do buffer*/
Task receber(void){
	/* a thread ou fica a espera ou executa uma tarefa*/
	pthread_mutex_lock(&mutex);
		while(taskCount==0){
			pthread_cond_wait(&podeCons, &mutex);
		}
		Task task = taskQueue[constptr];
		constptr=(constptr+1)%N;
		taskCount--;
	pthread_cond_signal(&podeProd);
	pthread_mutex_unlock(&mutex);
	return task;
}

void *threadCadaClient(void *arg){
	DataCenter *dc=arg;
	while(1){
		Task task= receber();
		/* e depois com a task q recebeu, ou seja com as informaçoes
		de início de sessao do client q recebeu, vamos executar o switch
		para o client por os comandos*/
		executa_comandos(dc, &task);
	}
		
	return NULL;
}

static void sig_handler(int sig) {

  if (sig == SIGPIPE) {
    if (signal(SIGPIPE, sig_handler) == SIG_ERR) {
      signal(SIGPIPE, SIG_IGN);
    }
  }

}

int main(int argc, char **argv){
	signal(SIGPIPE, sig_handler);
	DataCenter dc;
	datacenter_init(&dc);

	if (argc != 8) {
		fprintf(stderr, "Usage: %s <servers> <ram> <disk> <cpus> <cores-da-maquina-local> <max_clients> <register_pipe_path>\n", argv[0]);
		return 1;
	}

	size_t servers;
	size_t ram;
	size_t disk;
	size_t max_clients;
	double cpu;
	double cores;
	char register_pipe_path[FILENAME_MAX];


	if (parse_size_t_arg(argv[1], &servers) != 0 ||
	    parse_size_t_arg(argv[2], &ram) != 0 ||
	    parse_size_t_arg(argv[3], &disk) != 0 ||
	    parse_double_arg(argv[4], &cpu) != 0 ||
	    parse_double_arg(argv[5], &cores) != 0 ||
	    parse_size_t_arg(argv[6], &max_clients) != 0 || max_clients == 0) {
		fprintf(stderr, "Invalid command line arguments.\n");
		return 1;
	}

	N=max_clients;
	taskQueue = malloc(N*sizeof(Task));

	if(strlen(argv[7])>=FILENAME_MAX){
		printf("Nome do ficheiro demasiado longo");
		return 1;
	}

	strcpy(register_pipe_path, argv[7]);	
	
	strcpy(global_register_pipe_path, register_pipe_path);

	Resources resources = {
		.ram = ram,
		.disk = disk,
		.cpu = cpu,
	};

	if(datacenter_configure(&dc, servers, &resources) != 0){
		fprintf(stderr, "Failed to configure Data Center.\n");
		return 1;
	}

	dc.cores_maquina=cores;

	unlink(register_pipe_path);
	/* fazer o FIFO (permissao 0666 para qualquer utilizador poder ler/escrever no pipe) */
	if( mkfifo(register_pipe_path,  0666) ==-1){
		if(errno !=EEXIST){
			printf("Could not create FIFO file\n"); // se o FIFO ja existir da -1
			return 1;
		}
	}

	pthread_t thread[max_clients];
	pthread_mutex_init(&mutex, NULL);
	pthread_cond_init(&podeCons, NULL);
	pthread_cond_init(&podeProd, NULL);

	for(size_t i=0; i<max_clients;i++){
		if(pthread_create(&thread[i], NULL, threadCadaClient, &dc)!=0){
			perror("failed to create thread");
		}
	}

	int fd = open(global_register_pipe_path, O_RDWR);
	if(fd==-1) return 1;

	while(1){
		Task task;
		memset(&task, 0, sizeof(task));
		char opcode;
		/* este vai ler o pedido do client de início de sessao */
		ssize_t n = read(fd , &opcode, 1);
		if(n<=0) continue;
		read(fd,task.requestPipe,sizeof(task.requestPipe) );
		read(fd,task.responsePipe,sizeof(task.responsePipe));
		read(fd,&task.client_id,sizeof(task.client_id));
		read(fd,&task.client_pid,sizeof(task.client_pid));
		enviar(task);

	}

	pthread_mutex_destroy(&mutex);
	pthread_cond_destroy(&podeProd);
	pthread_cond_destroy(&podeCons);
}