#include "process_queue.h"

/* Desconecta un nodo de la cola asumiendo que q->mutex ya esta adquirido. */
static Process* queue_unlink_node(ProcessQueue* q, QueueNode* prev, QueueNode* target) {
    if (!q || !target) return NULL;

    if (prev == NULL) {
        q->head = target->next;
        if (q->head == NULL) {
            q->tail = NULL;
        }
    } else {
        prev->next = target->next;
        if (target == q->tail) {
            q->tail = prev;
        }
    }

    q->size--;
    Process* proc = target->proc;
    free(target);
    return proc;
}

/* Busca el nodo con menor remaining_time (desempate: arrival_time, luego pid).
 * Asume que q->mutex ya esta adquirido. */
static void queue_find_min_remaining_locked(ProcessQueue* q, QueueNode** out_prev, QueueNode** out_best) {
    *out_prev = NULL;
    *out_best = NULL;
    if (!q || !q->head) return;

    QueueNode* prev_best = NULL;
    QueueNode* best = q->head;
    QueueNode* prev = q->head;
    QueueNode* curr = q->head->next;

    while (curr) {
        Process* a = curr->proc;
        Process* b = best->proc;
        bool is_better =
            (a->remaining_time < b->remaining_time) ||
            (a->remaining_time == b->remaining_time && a->arrival_time < b->arrival_time) ||
            (a->remaining_time == b->remaining_time && a->arrival_time == b->arrival_time && a->pid < b->pid);

        if (is_better) {
            best = curr;
            prev_best = prev;
        }
        prev = curr;
        curr = curr->next;
    }

    *out_prev = prev_best;
    *out_best = best;
}

static void queue_destroy_internal(ProcessQueue* q, bool free_processes) {
    if (!q) return;

    pthread_mutex_lock(&q->mutex);
    QueueNode* curr = q->head;
    while (curr) {
        QueueNode* next = curr->next;
        if (free_processes && curr->proc) {
            pcb_destroy(curr->proc);
        }
        free(curr);
        curr = next;
    }
    q->head = NULL;
    q->tail = NULL;
    q->size = 0;
    pthread_mutex_unlock(&q->mutex);
    pthread_mutex_destroy(&q->mutex);
}

void queue_init(ProcessQueue* q) {
    if (!q) return;
    q->head = NULL;
    q->tail = NULL;
    q->size = 0;
    pthread_mutex_init(&q->mutex, NULL);
}

void queue_destroy(ProcessQueue* q) {
    queue_destroy_internal(q, false);
}

void queue_destroy_with_processes(ProcessQueue* q) {
    queue_destroy_internal(q, true);
}

void queue_lock(ProcessQueue* q) {
    if (q) {
        pthread_mutex_lock(&q->mutex);
    }
}

void queue_unlock(ProcessQueue* q) {
    if (q) {
        pthread_mutex_unlock(&q->mutex);
    }
}

bool queue_enqueue(ProcessQueue* q, Process* proc) {
    if (!q || !proc) return false;

    QueueNode* node = (QueueNode*)malloc(sizeof(QueueNode));
    if (!node) {
        perror("Error al asignar memoria para nodo de cola");
        return false;
    }
    node->proc = proc;
    node->next = NULL;

    pthread_mutex_lock(&q->mutex);
    if (q->tail == NULL) {
        q->head = node;
        q->tail = node;
    } else {
        q->tail->next = node;
        q->tail = node;
    }
    q->size++;
    pthread_mutex_unlock(&q->mutex);
    return true;
}

Process* queue_dequeue(ProcessQueue* q) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    Process* proc = queue_unlink_node(q, NULL, q->head);
    pthread_mutex_unlock(&q->mutex);
    return proc;
}

Process* queue_peek(ProcessQueue* q) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    Process* proc = q->head ? q->head->proc : NULL;
    pthread_mutex_unlock(&q->mutex);
    return proc;
}

bool queue_is_empty(ProcessQueue* q) {
    if (!q) return true;

    pthread_mutex_lock(&q->mutex);
    bool empty = (q->size == 0);
    pthread_mutex_unlock(&q->mutex);
    return empty;
}

int queue_size(ProcessQueue* q) {
    if (!q) return 0;

    pthread_mutex_lock(&q->mutex);
    int s = q->size;
    pthread_mutex_unlock(&q->mutex);
    return s;
}

Process* queue_extract_min_remaining(ProcessQueue* q) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    QueueNode* prev_best = NULL;
    QueueNode* best = NULL;
    queue_find_min_remaining_locked(q, &prev_best, &best);
    Process* proc = queue_unlink_node(q, prev_best, best);
    pthread_mutex_unlock(&q->mutex);
    return proc;
}

Process* queue_peek_min_remaining(ProcessQueue* q) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    QueueNode* prev_best = NULL;
    QueueNode* best = NULL;
    queue_find_min_remaining_locked(q, &prev_best, &best);
    Process* proc = best ? best->proc : NULL;
    pthread_mutex_unlock(&q->mutex);
    return proc;
}

Process* queue_extract_arrived(ProcessQueue* q, int current_tick) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    QueueNode* prev = NULL;
    QueueNode* curr = q->head;
    while (curr) {
        if (curr->proc && curr->proc->arrival_time <= current_tick) {
            Process* proc = queue_unlink_node(q, prev, curr);
            pthread_mutex_unlock(&q->mutex);
            return proc;
        }
        prev = curr;
        curr = curr->next;
    }
    pthread_mutex_unlock(&q->mutex);
    return NULL;
}

Process* queue_find_by_pid(ProcessQueue* q, int pid) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    QueueNode* curr = q->head;
    while (curr) {
        if (curr->proc && curr->proc->pid == pid) {
            Process* proc = curr->proc;
            pthread_mutex_unlock(&q->mutex);
            return proc;
        }
        curr = curr->next;
    }
    pthread_mutex_unlock(&q->mutex);
    return NULL;
}

Process* queue_remove_by_pid(ProcessQueue* q, int pid) {
    if (!q) return NULL;

    pthread_mutex_lock(&q->mutex);
    QueueNode* prev = NULL;
    QueueNode* curr = q->head;
    while (curr) {
        if (curr->proc && curr->proc->pid == pid) {
            Process* proc = queue_unlink_node(q, prev, curr);
            pthread_mutex_unlock(&q->mutex);
            return proc;
        }
        prev = curr;
        curr = curr->next;
    }
    pthread_mutex_unlock(&q->mutex);
    return NULL;
}
