#ifndef PROCESS_QUEUE_H
#define PROCESS_QUEUE_H

#include "common.h"
#include "pcb.h"

typedef struct QueueNode {
    Process* proc;
    struct QueueNode* next;
} QueueNode;

typedef struct ProcessQueue {
    QueueNode* head;
    QueueNode* tail;
    int size;
    pthread_mutex_t mutex;
} ProcessQueue;

// Inicializacion y destruccion
void queue_init(ProcessQueue* q);
void queue_destroy(ProcessQueue* q);
void queue_destroy_with_processes(ProcessQueue* q);

// Control de exclusion mutua manual (cuando se requieran operaciones compuestas)
void queue_lock(ProcessQueue* q);
void queue_unlock(ProcessQueue* q);

// Operaciones hilo-seguras basicas
bool queue_enqueue(ProcessQueue* q, Process* proc);
Process* queue_dequeue(ProcessQueue* q);
Process* queue_peek(ProcessQueue* q);
bool queue_is_empty(ProcessQueue* q);
int queue_size(ProcessQueue* q);

// Operaciones especializadas para Scheduling, admision y consultas CLI
Process* queue_extract_min_remaining(ProcessQueue* q);
Process* queue_peek_min_remaining(ProcessQueue* q);
Process* queue_extract_arrived(ProcessQueue* q, int current_tick);
Process* queue_find_by_pid(ProcessQueue* q, int pid);
Process* queue_remove_by_pid(ProcessQueue* q, int pid);

#endif // PROCESS_QUEUE_H
