#ifndef DATACENTER__H
#define DATACENTER__H

#include <stdio.h>
#include <sys/types.h>
#include <pthread.h>

#include "resources.h"
#include "../common/constants.h"
#include "../common/filesystem.h"

typedef struct VMList{
    char vm_id[MAX_VM_ID];
    char vm_type_id[MAX_STRING_SIZE];
    unsigned int client_id;
    size_t server_id;
    char state;
} VMList;

typedef struct VMType{
  char id[MAX_STRING_SIZE];        // Id of VM type. eg: "V1"
  char input_folder[MAX_PATH_SIZE];  // Folder with input for executable
  char exec_path[MAX_PATH_SIZE];     // Path for executable
  Resources required;
} VMType;

typedef enum {
  VM_STATE_RESERVED,   // placed on a Server, process not started yet (waiting for 'A' command)
  VM_STATE_RUNNING,    // process launched (fork()/exec() called), `pid` is valid
  VM_STATE_TERMINATED  // wait() called, process finished
} VMState;

typedef struct Server Server;

typedef struct VM {
  char id[MAX_VM_ID_STRING]; // VM id. eg: "R1_V1_1"
  VMType *type;   // VM type.
  Server *server; // Server where the VM is placed.
  pid_t pid;      // PID of executable file.
  VMState state;  // State of the VM.
  unsigned int client_id;
} VM;

typedef struct Server {
	size_t id;		     // Server ID (1, 2, 3, ...)
	Resources total;     // Resources that Server has.
	Resources available; // Resources still available.
    size_t num_servers;
	VM *hosted_vms[MAX_HOSTED_VMS];
    size_t num_hosted_vms;
    pthread_mutex_t lock;  // protects available, hosted_vms, num_hosted_vms
} Server;

typedef enum {
    RES_STATE_PENDING,   // Reserved via 'R', waiting for 'A'
    RES_STATE_RUNNING,   // 'A' was called
    RES_STATE_FINISHED   // All VMs in this reservation have terminated
} ReservationState;

typedef struct ReservationPair {
    char vm_type_id[MAX_STRING_SIZE]; // VM type. e.g: "V1"       
    size_t amount;                    // Amount of VMs with the given type being reserved.
    size_t server_id;                 // Server where each VM will be running on.

    VMType *vm_type;                   // Used for search optimization.
} ReservationItem;

typedef struct Reservation {
	char id[MAX_STRING_SIZE];                       // id of reservation.

	ReservationItem items[MAX_RESERVATIONS_ITEMS];  // List of reservations items , cada inidice tem uma struct reservationItem
    size_t items_count; /// numero de structs

	VM *vms[MAX_RESERVATION_VMS];                   // List of VMs in this reservation. por cada quantidade de uma certa vm fica tipo [res_maria1, resmaria2,resmaria3,resjoao4]
	size_t num_vms;                                 // Number of VMs in this reservation.
    unsigned int client_id;
	ReservationState state;                         // State of the reservation.
    unsigned int timeout;
    pid_t client_pid;
} Reservation;

typedef struct DataCenter {
	Server *servers;			     // List of Servers.
	size_t num_servers;              // Number of Servers.
    double cores_maquina;
	VMType vm_types[MAX_VM_TYPES];
    size_t num_vm_types;
 
	Reservation reservations[MAX_RESERVATIONS]; // [res_maria , res_joao] lista com structs Reservation
    size_t num_reservations;
 
	int configured;		      // Whether the datacenter is configured or not.
    pthread_rwlock_t types_lock; // protects vm_types / num_vm_types
    pthread_mutex_t res_lock;    // protects reservations / num_reservations and VM/reservation states
    pthread_mutex_t reap_lock;   // serializes reapers
} DataCenter;

/**
 * Initializes a Data Center.
 *
 * @param dc DataCenter being initialized.
 */
void datacenter_init(DataCenter *dc);

/**
 * Destroys a Data Center.
 *
 * @param dc DatacCenter being destroyed.
 */
void datacenter_destroy(DataCenter *dc);

/**
 * Configures a given Data Center.
 *
 * @param dc Pointer to Datacenter being configured.
 * @param resources Pointer to resources of every PC on the Datacenter.
 *
 * @return 0 on success.
 * @return 1 on error.
 */
int datacenter_configure(DataCenter *dc, size_t num_pcs, Resources *resources);

/**
 * Defines a VM for the Data Center
 *
 * @param dc Pointer to a Data Center.
 * @param type Pointer to VM type.
 * 
 * @return 0 on success.
 * @return 1 on error.
 */
int datacenter_define_VM(DataCenter *dc, struct VMType *type);

/**
 * Reserves a set of VMs for a given reservation.
 *
 * @param dc Pointer to a Data Center.
 * @param reservation Pointer to a Reservation.
 * 
 * @return 0 on success.
 * @return 1 on error.
 */
int datacenter_reserve(DataCenter *dc, Reservation *reservation);

/**
 * Lists the current state of the Data Center.
 *
 * @param dc Pointer to a Data Center.
 * 
 * @return 0 on success.
 * @return 1 on error.
 */
int datacenter_list(DataCenter *dc);

/**
 * Executes a reservation, launching the VMs.
 *
 * @param dc Pointer to a Data Center.
 * @param reservation_id ID of the reservation to execute.
 * 
 * @return 0 on success.
 * @return 1 on error.
 */
int datacenter_execute(DataCenter *dc, const char *reservation_id);

/**
 * Executes a delay command, reaping finished VMs during the wait.
 * 
 * @param dc Pointer to the DataCenter.
 * @param delay_ms Delay in ms.
 */
void datacenter_wait(DataCenter *dc, unsigned int delay_ms);

/**
 * Checks for terminated child processes non-blockingly, reaps them,
 * returns resources to physical servers, and destroys finished reservations.
 *
 * @param dc Pointer to the DataCenter.
 */
void datacenter_reap_finished_vms(DataCenter *dc);

VMList *datacenter_list_snapshot(DataCenter *dc, size_t *count);
void delete_vm_pending(DataCenter *dc, const char *id, unsigned int client_id);

#endif // DATACENTER__H