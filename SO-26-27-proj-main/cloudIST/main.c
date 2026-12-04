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
#include <semaphore.h>
#include <signal.h>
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

typedef struct {
	char req_pipe[MAX_PIPE_PATH_LENGTH];
	char resp_pipe[MAX_PIPE_PATH_LENGTH];
	unsigned int client_id;
} SessionRequest;


typedef struct {
	SessionRequest *slots;
	size_t capacity;
	size_t head; 
	size_t tail;
	pthread_mutex_t mutex;
	sem_t free_slots;
	sem_t used_slots; 
} RequestBuffer;

typedef struct {
	DataCenter *dc;
	RequestBuffer buffer;
	size_t servers;
	size_t ram;
	size_t disk;
	double cpu;
} Server_comum;





static void buffer_put(RequestBuffer *b, const SessionRequest *req) {
	while (sem_wait(&b->free_slots) == -1 && errno == EINTR);                   

	pthread_mutex_lock(&b->mutex);
	b->slots[b->tail] = *req;
	b->tail = (b->tail + 1) % b->capacity;
	pthread_mutex_unlock(&b->mutex);

	sem_post(&b->used_slots); 
}

static void buffer_get(RequestBuffer *b, SessionRequest *req) {
	while (sem_wait(&b->used_slots) == -1 && errno == EINTR);

	pthread_mutex_lock(&b->mutex);
	*req = b->slots[b->head];
	b->head = (b->head + 1) % b->capacity;
	pthread_mutex_unlock(&b->mutex);

	sem_post(&b->free_slots);
}

static void serve_session(Server_comum *comum, const SessionRequest *sess) {
	DataCenter *dc = comum->dc;
	char opcode;
	char result = 0;
	int fd_req = open(sess->req_pipe, O_RDONLY);
	if (fd_req == -1) return;

	int fd_resp = open(sess->resp_pipe, O_WRONLY);
	if (fd_resp == -1) {
		close(fd_req);
		return;
	}

	char buffer[sizeof(result) + sizeof(comum->servers) + sizeof(comum->ram) + sizeof(comum->disk) + sizeof(comum->cpu)];
	size_t offset = 0;
	memcpy(buffer + offset, &result, sizeof(result));
	offset += sizeof(result);
	memcpy(buffer + offset, &comum->servers, sizeof(comum->servers));
	offset += sizeof(comum->servers);
	memcpy(buffer + offset, &comum->ram, sizeof(comum->ram));
	offset += sizeof(comum->ram);
	memcpy(buffer + offset, &comum->disk, sizeof(comum->disk));
	offset += sizeof(comum->disk);
	memcpy(buffer + offset, &comum->cpu, sizeof(comum->cpu));
	offset += sizeof(comum->cpu);

	int client_ativo = 1;
	if (write(fd_resp, buffer, offset) != (ssize_t) offset) client_ativo = 0;

	while (client_ativo) {
		ssize_t n = read(fd_req, &opcode, sizeof(opcode));
		if (n <= 0) {        
			client_ativo = 0;
			break;
		}

		switch (opcode) {
		/*DISCONNECT*/
		case 2:
			client_ativo = 0;
			break;

		/*DEFINE*/
		case 3: {
			VMType vm_type;
			memset(&vm_type, 0, sizeof(vm_type));

			read(fd_req, &vm_type.id, sizeof(vm_type.id));
			read(fd_req, &vm_type.input_folder, sizeof(vm_type.input_folder));
			read(fd_req, &vm_type.exec_path, sizeof(vm_type.exec_path));
			read(fd_req, &vm_type.required.ram, sizeof(vm_type.required.ram));
			read(fd_req, &vm_type.required.disk, sizeof(vm_type.required.disk));
			read(fd_req, &vm_type.required.cpu, sizeof(vm_type.required.cpu));

			result = (datacenter_define_VM(dc, &vm_type) == 0) ? 0 : 1;
			if (write(fd_resp, &result, 1) != 1) client_ativo = 0;
			break;
		}

		/*RESERVE*/
		case 4: {
			Reservation reservation;
			memset(&reservation, 0, sizeof(reservation));

			read(fd_req, &reservation.id, sizeof(reservation.id));
			read(fd_req, &reservation.items_count, sizeof(reservation.items_count));
			if (reservation.items_count > MAX_RESERVATIONS_ITEMS) {
				client_ativo = 0;  
				break;
			}
			for (size_t i = 0; i < reservation.items_count; i++) {
				read(fd_req, &reservation.items[i].vm_type_id, sizeof(reservation.items[i].vm_type_id));
				read(fd_req, &reservation.items[i].amount, sizeof(reservation.items[i].amount));
				read(fd_req, &reservation.items[i].server_id, sizeof(reservation.items[i].server_id));
			}
			reservation.client_id = (int) sess->client_id;

			result = (datacenter_reserve(dc, &reservation) == 0) ? 0 : 1;
			if (write(fd_resp, &result, 1) != 1) client_ativo = 0;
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
			datacenter_reap_finished_vms(dc);   /* ANTES dos locks */

			pthread_rwlock_rdlock(&dc->types_lock);
			for (size_t i = 0; i < dc->num_servers; i++)
				pthread_mutex_lock(&dc->servers[i].lock);
			pthread_mutex_lock(&dc->res_lock);

			size_t total = 0;
			for (size_t i = 0; i < dc->num_servers; i++)
				total += dc->servers[i].num_hosted_vms;

			result = 0;
			write(fd_resp, &result, 1);
			write(fd_resp, &total, sizeof(total));

			for (size_t i = 0; i < dc->num_servers; i++) {
				Server *server = &dc->servers[i];
				for (size_t j = 0; j < server->num_hosted_vms; j++) {
					VM *vm = server->hosted_vms[j];

					char vm_id[MAX_VM_ID_STRING] = {0};
					char type_id[MAX_STRING_SIZE] = {0};
					int cid = (int) vm->client_id;
					char state = (char) vm->state;

					strncpy(vm_id, vm->id, sizeof(vm_id) - 1);
					if (vm->type) strncpy(type_id, vm->type->id, sizeof(type_id) - 1);

					write(fd_resp, vm_id, sizeof(vm_id));
					write(fd_resp, type_id, sizeof(type_id));
					write(fd_resp, &cid, sizeof(cid));
					write(fd_resp, &server->id, sizeof(server->id));
					write(fd_resp, &state, sizeof(state));
				}
			}

			pthread_mutex_unlock(&dc->res_lock);
			for (size_t i = dc->num_servers; i-- > 0; )
				pthread_mutex_unlock(&dc->servers[i].lock);
			pthread_rwlock_unlock(&dc->types_lock);
			break;
		}

		default:
			client_ativo = 0;
			break;
		}
	}
		close(fd_req);
	close(fd_resp);
}

static void *worker(void *arg) {
	Server_comum *comum = arg;
	SessionRequest sess;

	for (;;) {
		buffer_get(&comum->buffer, &sess);
		serve_session(comum, &sess);
	}
	return NULL;
}



int main(int argc, char **argv) {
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

	if (strlen(argv[7]) >= FILENAME_MAX) {
		fprintf(stderr, "Nome do ficheiro demasiado longo\n");
		return 1;
	}
	strcpy(register_pipe_path, argv[7]);

	Resources resources = {
		.ram = ram,
		.disk = disk,
		.cpu = cpu,
	};

	if (datacenter_configure(&dc, servers, &resources) != 0) {
		fprintf(stderr, "Failed to configure Data Center.\n");
		return 1;
	}
	dc.cores_maquina = cores;

	signal(SIGPIPE, SIG_IGN);

	Server_comum comum = { .dc = &dc, .servers = servers, .ram = ram, .disk = disk, .cpu = cpu };
	comum.buffer.capacity = max_clients;
	comum.buffer.slots = calloc(max_clients, sizeof(SessionRequest));
	if (comum.buffer.slots == NULL) {
		perror("calloc");
		return 1;
	}
	pthread_mutex_init(&comum.buffer.mutex, NULL);
	sem_init(&comum.buffer.free_slots, 0, (unsigned int) max_clients);
	sem_init(&comum.buffer.used_slots, 0, 0);

	unlink(register_pipe_path);
	if (mkfifo(register_pipe_path, 0666) == -1) {
		if (errno != EEXIST) {
			fprintf(stderr, "Could not create FIFO file\n");
			return 1;
		}
	}

	pthread_t *tids = malloc(max_clients * sizeof(pthread_t));
	if (tids == NULL) {
		perror("malloc");
		return 1;
	}
	for (size_t t = 0; t < max_clients; t++) {
		if (pthread_create(&tids[t], NULL, worker, &comum) != 0) {
			fprintf(stderr, "Failed to create worker thread.\n");
			return 1;
		}
	}

	printf("Opening %s\n", register_pipe_path);
	int fd = open(register_pipe_path, O_RDWR);
	if (fd == -1) return 1;

	for (;;) {
		char opcode;
		SessionRequest req;
		memset(&req, 0, sizeof(req));

		ssize_t n = read(fd, &opcode, sizeof(opcode));
		if (n <= 0) continue;
		if (opcode != 1) continue;

		if (read(fd, req.req_pipe, sizeof(req.req_pipe)) != (ssize_t) sizeof(req.req_pipe)) continue;
		if (read(fd, req.resp_pipe, sizeof(req.resp_pipe)) != (ssize_t) sizeof(req.resp_pipe)) continue;
		if (read(fd, &req.client_id, sizeof(req.client_id)) != (ssize_t) sizeof(req.client_id)) continue;

		req.req_pipe[sizeof(req.req_pipe) - 1] = '\0';
		req.resp_pipe[sizeof(req.resp_pipe) - 1] = '\0';

		buffer_put(&comum.buffer, &req);
	}
}