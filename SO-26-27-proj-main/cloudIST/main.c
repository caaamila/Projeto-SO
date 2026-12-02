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

// static void *worker(void *arg) {
//   Work *w = arg;
//   for (;;) {
//     pthread_mutex_lock(&w->m);
//     int i;
// 	if(w->next < w->n){
// 		i=w->next;
// 		w->next++;
// 	}
// 	else{
// 		i=-1;
// 	}
//     pthread_mutex_unlock(&w->m);
//     if (i < 0) break;
	
//     char path[MAX_PATH_SIZE*2];
//     snprintf(path, sizeof path, "%s/%s", w->dir, w->files[i]->d_name);
//     process_file(w->dc, path);
//   }
//   return NULL;
// }
////////////////////////////////

int main(int argc, char **argv){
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

	if(strlen(argv[7])>=FILENAME_MAX){
		printf("Nome do ficheiro demasiado longo");
		return 1;
	}

	strcpy(register_pipe_path, argv[7]);	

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
	/* fazer o FIFO (averiguar se a permissao está bem) */
	if( mkfifo(register_pipe_path,  0666) ==-1){
		if(errno !=EEXIST){
			printf("Could not create FIFO file\n"); // se o FIFO ja existir da -1
			return 1;
		}
	}

	printf("Opening %s\n", register_pipe_path);
	int fd = open(register_pipe_path, O_RDWR);
	if(fd==-1) return 1;

	char opcode;
	char requestPipe[sizeof(char)*40];
	char responsePipe[sizeof(char)*40];
	unsigned int client_id;
	
	while(1){
		/* este vai ler o pedido do client de início de sessao */
		ssize_t n = read(fd,&opcode,1);
		if(n<=0) continue;
		read(fd,requestPipe,sizeof(requestPipe) );
		read(fd,responsePipe,sizeof(responsePipe));
		read(fd,&client_id,sizeof(client_id));
		printf("%d\n%s\n%s\n%u ----------\n", opcode, requestPipe, responsePipe, client_id);


		int fd_req= open(requestPipe, O_RDONLY);
		if(fd_req==-1) return 1;

		int fd_resp = open(responsePipe, O_WRONLY);
		if(fd_resp==-1) return 1;

		char result=0;
		char buffer[sizeof(result)+sizeof(servers)+sizeof(ram)+sizeof(disk)+sizeof(cpu)];
		size_t offset= 0;

		memcpy(buffer+offset, &result, sizeof(result));
		offset += sizeof(result);
		memcpy(buffer+offset, &servers, sizeof(servers));
		offset += sizeof(servers);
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
			case 3:
				VMType vm_type;
				//inicializa tudo a 0 na struct
				memset(&vm_type, 0, sizeof(vm_type));

				read(fd_req, &vm_type.id, sizeof(vm_type.id));
				read(fd_req, &vm_type.input_folder, sizeof(vm_type.input_folder));
				read(fd_req, &vm_type.exec_path, sizeof(vm_type.exec_path));
				read(fd_req, &vm_type.required.ram, sizeof(vm_type.required.ram));
				read(fd_req, &vm_type.required.disk, sizeof(vm_type.required.disk));
				read(fd_req, &vm_type.required.cpu, sizeof(vm_type.required.cpu));

				if(datacenter_define_VM(&dc, &vm_type)==0){
					result=0;
				}
				else
					result =1;

				if (write(fd_resp, &result, 1) != 1) {
        			client_ativo = 0;
    			}
				break;

			/*RESERVE*/	
			case 4:
				Reservation reservation;

				memset(&reservation, 0, sizeof(reservation));

				read(fd_req, &reservation.id, sizeof(reservation.id));
				read(fd_req, &reservation.items_count, sizeof(reservation.items_count));
				for(size_t i=0; i<reservation.items_count; i++){
					read(fd_req, &reservation.items[i].vm_type_id, sizeof(reservation.items[i].vm_type_id));
					read(fd_req, &reservation.items[i].amount, sizeof(reservation.items[i].amount));
					read(fd_req, &reservation.items[i].server_id, sizeof(reservation.items[i].server_id));
				}

				if(datacenter_reserve(&dc, &reservation)==0) result=0;
				else result=1;

				if(write(fd_resp, &result , 1)!=1){
					client_ativo=0;
				}
				break;

			/*RUN*/
			case 5: {
				char res_id[MAX_STRING_SIZE] = {0};

				if (read(fd_req, res_id, sizeof(res_id)) != (ssize_t) sizeof(res_id)) {
					client_ativo = 0;
					break;
				}

				result = (datacenter_execute(&dc, res_id) == 0) ? 0 : 1;

				if (write(fd_resp, &result, 1) != 1) client_ativo = 0;
				
				break;
			}

			/*LIST*/
			case 6: {
				datacenter_reap_finished_vms(&dc);

				/* mesma ordem de locks do datacenter_list */
				pthread_rwlock_rdlock(&dc.types_lock);
				for (size_t i = 0; i < dc.num_servers; i++)
					pthread_mutex_lock(&dc.servers[i].lock);
				pthread_mutex_lock(&dc.res_lock);

				size_t total = 0;
				for (size_t i = 0; i < dc.num_servers; i++)
					total += dc.servers[i].num_hosted_vms;

				size_t entry_size = MAX_VM_ID_STRING + MAX_STRING_SIZE + sizeof(int) + sizeof(size_t) + 1;
				size_t msg_size = 1 + sizeof(size_t) + total * entry_size;
				char *msg = calloc(1, msg_size);

				if (msg != NULL) {
					size_t off = 0;
					msg[off++] = 0;                              
					memcpy(msg + off, &total, sizeof(total));
					off += sizeof(total);

					for (size_t i = 0; i < dc.num_servers; i++) {
						Server *server = &dc.servers[i];
						for (size_t j = 0; j < server->num_hosted_vms; j++) {
							VM *vm = server->hosted_vms[j];

							strncpy(msg + off, vm->id, MAX_VM_ID_STRING - 1);
							off += MAX_VM_ID_STRING;
							if (vm->type) strncpy(msg + off, vm->type->id, MAX_STRING_SIZE - 1);
							off += MAX_STRING_SIZE;

							memcpy(msg + off, &vm->client_id, sizeof(vm->client_id));
							off += sizeof(vm->client_id);
							memcpy(msg + off, &server->id, sizeof(server->id));
							off += sizeof(server->id);
							msg[off++] = (char) vm->state;
						}
					}
				}

				pthread_mutex_unlock(&dc.res_lock);
				for (size_t i = dc.num_servers; i-- > 0; )
					pthread_mutex_unlock(&dc.servers[i].lock);
				pthread_rwlock_unlock(&dc.types_lock);

				if (msg == NULL) {
					result = 1;
					if (write(fd_resp, &result, 1) != 1) client_ativo = 0;
				} else {
					if (write(fd_resp, msg, msg_size) != (ssize_t) msg_size) client_ativo = 0;
					free(msg);
				}
				break;
			}

			default:
				client_ativo=0;
				break;
			}
			// close(fd_req);
			// close(fd_resp);
		}
	}
	close(fd);


	// struct dirent **lista;
	// int n = scandir(dir, &lista, filtro, alphasort); //devolve o numero de ficheiros q obedecem ao filtro
	// if (n == -1) {
	// 	perror("scandir");
	// 	datacenter_destroy(&dc);
	// 	return 1;
	// }

////////////////// novo	
	// Work w = { .dc = &dc, .files = lista, .n = n, .next = 0, .dir = argv[6] };
	// pthread_mutex_init(&w.m, NULL);

	// size_t nthreads = (size_t)n < max_threads ? (size_t)n : max_threads;
	// pthread_t *tids = malloc((nthreads ? nthreads : 1) * sizeof(pthread_t));
	// if (tids == NULL) {
	// 	perror("malloc");
	// 	nthreads = 0;
	// }

	// size_t created = 0;
	// for (size_t t = 0; t < nthreads; t++) {
	// 	if (pthread_create(&tids[t], NULL, worker, &w) != 0) {
	// 		fprintf(stderr, "Failed to create thread.\n");
	// 		break;
	// 	}
	// 	created++;
	// }

	// if (created == 0)
	// 	worker(&w);
 
	// for (size_t t = 0; t < created; t++)
	// 	pthread_join(tids[t], NULL);
 
	// pthread_mutex_destroy(&w.m);
	// free(tids);
	// for (int i = 0; i < n; i++)
	// 	free(lista[i]);
	// free(lista);
 
	// datacenter_destroy(&dc);
	// return 0;

//////////////////////////	
}