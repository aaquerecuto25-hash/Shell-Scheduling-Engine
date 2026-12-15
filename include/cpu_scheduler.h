#ifndef CPU_SCHEDULER_H
#define CPU_SCHEDULER_H

// ============================================================================
// MODULO 4 (Fase I) + MODULO 14 (Fase II): Integracion Sincrona de la MMU
// Issue #19 - Hilo Motor de Scheduling acoplado sincronamente a la MMU
// ============================================================================

#include "common.h"               // Incluye tipos estandar, pthread y utilidades
#include "pcb.h"                  // Incluye estructura Process (PCB desacoplado de la MMU)
#include "process_queue.h"        // Incluye cola hilo-segura de procesos
#include "scheduler_algorithms.h" // Incluye politicas RR y SRTF
#include "metrics_gantt.h"        // Incluye diagrama de Gantt y estadisticas
#include "mmu.h"                  // Modulo 11: Definicion de MMU para acoplamiento sincrono
#include "page_replacement.h"     // Modulo 13: Acceso a paginas y reemplazo FIFO/LRU

#define DEFAULT_MS_PER_TICK 1000  // Retardo real por defecto: 1000 ms por tick
#define MIN_MS_PER_TICK       50  // Retardo minimo permitido en set_speed
#define MAX_MS_PER_TICK     5000  // Retardo maximo permitido en set_speed
#define DEFAULT_QUANTUM        2  // Quantum por defecto para Round Robin (2 ticks)

typedef struct {
    volatile int    clock_ticks;      // Reloj discreto global de la simulacion

    int             ms_per_tick;      // Milisegundos de retardo real por cada tick
    pthread_mutex_t speed_mutex;      // Mutex que protege ms_per_tick

    volatile bool   running;          // Indica si el hilo motor esta ejecutandose
    volatile bool   paused;           // Indica si el reloj esta pausado
    volatile bool   stop_requested;   // Indica si se solicito detener el hilo

    pthread_mutex_t ctrl_mutex;       // Mutex para control de estado y clock_ticks
    pthread_cond_t  ctrl_cond;        // Variable de condicion para reanudar tras pausa

    pthread_t thread;                 // Identificador del hilo POSIX del motor
    bool      thread_started;         // Indica si el hilo ya fue creado

    ProcessQueue* ready_queue;        // Cola de procesos listos (READY)
    ProcessQueue* pending_queue;      // Cola de procesos pendientes por arrival_time (NEW)
    ProcessQueue* all_processes;      // Lista global de todos los procesos del sistema
    GanttTracker  gantt_tracker;      // Rastreador del diagrama de Gantt y uso de CPU
    MMU*          mmu;                // Modulo 14: Referencia a la MMU para acceso sincrono por tick

    Process*        current_process;  // Proceso actualmente asignado a la CPU
    pthread_mutex_t current_mutex;    // Mutex que protege current_process

    SchedulerPolicy policy;           // Politica de planificacion activa (RR o SRTF)
    int             quantum;          // Quantum vigente para Round Robin
    pthread_mutex_t policy_mutex;     // Mutex que protege policy y quantum

    void (*on_process_complete)(Process* proc, int finish_tick); // Callback al finalizar proceso

} CpuScheduler;

// Inicializa el motor de scheduling enlazando colas y la MMU (Modulo 14)
void scheduler_init(CpuScheduler* scheduler,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes,
                    MMU* mmu,
                    void (*on_complete)(Process*, int));

void scheduler_destroy(CpuScheduler* scheduler);
int  scheduler_start(CpuScheduler* scheduler);
void scheduler_pause(CpuScheduler* scheduler);
void scheduler_resume(CpuScheduler* scheduler);
void scheduler_stop(CpuScheduler* scheduler);
void scheduler_join(CpuScheduler* scheduler);
void scheduler_set_speed(CpuScheduler* scheduler, int ms);
void scheduler_set_policy(CpuScheduler* scheduler, SchedulerPolicy policy, int quantum);
SchedulerPolicy scheduler_get_policy(CpuScheduler* scheduler);
int  scheduler_get_tick(CpuScheduler* scheduler);
Process* scheduler_get_current(CpuScheduler* scheduler);
void scheduler_print_status(CpuScheduler* scheduler);

#endif // CPU_SCHEDULER_H
