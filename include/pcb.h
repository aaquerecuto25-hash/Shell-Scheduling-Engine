#ifndef PCB_H
#define PCB_H

#include "common.h"

#define MAX_NAME_LEN 64
#define DEFAULT_PRIORITY 3
#define MIN_PRIORITY 1
#define MAX_PRIORITY 5

typedef enum {
    PROCESS_STATE_NEW,
    PROCESS_STATE_READY,
    PROCESS_STATE_RUNNING,
    PROCESS_STATE_BLOCKED,
    PROCESS_STATE_TERMINATED
} ProcessState;

typedef struct Process {
    int pid;
    char name[MAX_NAME_LEN];
    ProcessState state;
    int priority;

    int arrival_time;
    int burst_time;
    int remaining_time;
    int waiting_time;
    int turnaround_time;
    int response_time;
    int first_run_time;
    int completion_time;
} Process;

Process* pcb_create(const char* name, int burst_time, int priority, int arrival_time);
void pcb_destroy(Process* process);
const char* pcb_state_to_string(ProcessState state);
void pcb_print_details(const Process* process);

#endif
