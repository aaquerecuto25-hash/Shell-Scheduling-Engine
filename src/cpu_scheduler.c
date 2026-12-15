#include "cpu_scheduler.h"

#ifdef _WIN32
#include <windows.h>
#endif

static void sleep_ms(int ms) {
    if (ms <= 0) return;
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec  = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static void sleep_ms_interruptible(CpuScheduler* s, int total_ms) {
    int elapsed = 0;
    const int step = 50;
    while (elapsed < total_ms) {
        pthread_mutex_lock(&s->ctrl_mutex);
        bool stop = s->stop_requested;
        pthread_mutex_unlock(&s->ctrl_mutex);
        if (stop) break;

        int chunk = (total_ms - elapsed < step) ? (total_ms - elapsed) : step;
        sleep_ms(chunk);
        elapsed += chunk;
    }
}

static void* scheduler_thread_func(void* arg) {
    CpuScheduler* s = (CpuScheduler*)arg;
    Process* running = NULL;
    int ticks_on_cpu = 0;

    while (1) {
        pthread_mutex_lock(&s->ctrl_mutex);
        if (s->stop_requested) {
            pthread_mutex_unlock(&s->ctrl_mutex);
            break;
        }
        while (s->paused && !s->stop_requested) {
            pthread_cond_wait(&s->ctrl_cond, &s->ctrl_mutex);
        }
        if (s->stop_requested) {
            pthread_mutex_unlock(&s->ctrl_mutex);
            break;
        }
        int tick = s->clock_ticks;
        pthread_mutex_unlock(&s->ctrl_mutex);

        if (s->pending_queue) {
            Process* arrived;
            while ((arrived = queue_extract_arrived(s->pending_queue, tick)) != NULL) {
                if (s->all_processes) queue_lock(s->all_processes);
                arrived->state = PROCESS_STATE_READY;
                if (s->all_processes) queue_unlock(s->all_processes);
                queue_enqueue(s->ready_queue, arrived);
            }
        }

        pthread_mutex_lock(&s->speed_mutex);
        int ms = s->ms_per_tick;
        pthread_mutex_unlock(&s->speed_mutex);

        pthread_mutex_lock(&s->policy_mutex);
        SchedulerPolicy policy = s->policy;
        int quantum = s->quantum;
        pthread_mutex_unlock(&s->policy_mutex);

        Process* next;
        if (policy == POLICY_RR) {
            next = rr_select(s->ready_queue, running, &ticks_on_cpu, quantum);
        } else {
            next = srtf_select(s->ready_queue, running);
            if (next != running) {
                ticks_on_cpu = 0;
            }
        }
        running = next;

        int active_pid = -1;
        int ref_index  = -1;
        if (running != NULL) {
            if (s->all_processes) queue_lock(s->all_processes);
            running->state = PROCESS_STATE_RUNNING;
            if (running->first_run_time < 0) {
                running->first_run_time = tick;
                running->response_time  = tick - running->arrival_time;
            }
            active_pid = running->pid;
            ref_index  = running->burst_time - running->remaining_time;
            if (s->all_processes) queue_unlock(s->all_processes);
        }

        pthread_mutex_lock(&s->current_mutex);
        s->current_process = running;
        pthread_mutex_unlock(&s->current_mutex);

        if (running != NULL && s->mmu != NULL) {
            mmu_access_page(s->mmu, active_pid, ref_index, tick);
        }

        gantt_record_tick(&s->gantt_tracker, tick, running);

        Process* completed_proc = NULL;
        int completed_tick = 0;
        int completed_pid  = -1;

        if (s->all_processes) {
            queue_lock(s->all_processes);
            QueueNode* node = s->all_processes->head;
            while (node) {
                Process* p = node->proc;
                if (p && p != running && p->state == PROCESS_STATE_READY) {
                    p->waiting_time++;
                }
                node = node->next;
            }
        }

        if (running != NULL) {
            running->remaining_time--;
            ticks_on_cpu++;

            if (running->remaining_time <= 0) {
                running->remaining_time  = 0;
                running->state           = PROCESS_STATE_TERMINATED;
                running->completion_time = tick + 1;
                running->turnaround_time = running->completion_time - running->arrival_time;
                running->waiting_time    = running->turnaround_time - running->burst_time;
                if (running->waiting_time < 0) running->waiting_time = 0;

                completed_proc = running;
                completed_tick = running->completion_time;
                completed_pid  = running->pid;
                running        = NULL;
                ticks_on_cpu   = 0;
            }
        }

        if (s->all_processes) {
            queue_unlock(s->all_processes);
        }

        if (completed_pid > 0 && s->mmu != NULL) {
            mmu_release_process_frames(s->mmu, completed_pid);
        }

        if (completed_proc && s->on_process_complete) {
            s->on_process_complete(completed_proc, completed_tick);
        }

        pthread_mutex_lock(&s->current_mutex);
        s->current_process = running;
        pthread_mutex_unlock(&s->current_mutex);

        pthread_mutex_lock(&s->ctrl_mutex);
        s->clock_ticks = tick + 1;
        pthread_mutex_unlock(&s->ctrl_mutex);

        sleep_ms_interruptible(s, ms);
    }

    if (running != NULL) {
        if (s->all_processes) queue_lock(s->all_processes);
        running->state = PROCESS_STATE_READY;
        if (s->all_processes) queue_unlock(s->all_processes);
        queue_enqueue(s->ready_queue, running);
    }

    pthread_mutex_lock(&s->current_mutex);
    s->current_process = NULL;
    pthread_mutex_unlock(&s->current_mutex);

    pthread_mutex_lock(&s->ctrl_mutex);
    s->running = false;
    pthread_mutex_unlock(&s->ctrl_mutex);

    return NULL;
}

void scheduler_init(CpuScheduler* scheduler,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes,
                    MMU* mmu,
                    void (*on_complete)(Process*, int)) {
    if (!scheduler) return;

    scheduler->clock_ticks         = 0;
    scheduler->ms_per_tick         = DEFAULT_MS_PER_TICK;
    scheduler->running             = false;
    scheduler->paused              = false;
    scheduler->stop_requested      = false;
    scheduler->thread_started      = false;
    scheduler->ready_queue         = ready_queue;
    scheduler->pending_queue       = pending_queue;
    scheduler->all_processes       = all_processes;
    scheduler->mmu                 = mmu;
    scheduler->current_process     = NULL;
    scheduler->policy              = POLICY_RR;
    scheduler->quantum             = DEFAULT_QUANTUM;
    scheduler->on_process_complete = on_complete;

    gantt_init(&scheduler->gantt_tracker);

    pthread_mutex_init(&scheduler->speed_mutex,   NULL);
    pthread_mutex_init(&scheduler->ctrl_mutex,    NULL);
    pthread_cond_init (&scheduler->ctrl_cond,     NULL);
    pthread_mutex_init(&scheduler->current_mutex, NULL);
    pthread_mutex_init(&scheduler->policy_mutex,  NULL);
}

void scheduler_destroy(CpuScheduler* scheduler) {
    if (!scheduler) return;

    gantt_destroy(&scheduler->gantt_tracker);

    pthread_mutex_destroy(&scheduler->speed_mutex);
    pthread_mutex_destroy(&scheduler->ctrl_mutex);
    pthread_cond_destroy (&scheduler->ctrl_cond);
    pthread_mutex_destroy(&scheduler->current_mutex);
    pthread_mutex_destroy(&scheduler->policy_mutex);
}

int scheduler_start(CpuScheduler* scheduler) {
    if (!scheduler) return -1;

    pthread_mutex_lock(&scheduler->ctrl_mutex);

    if (scheduler->thread_started) {
        if (scheduler->paused) {
            scheduler->paused = false;
            int tick = scheduler->clock_ticks;
            pthread_cond_signal(&scheduler->ctrl_cond);
            pthread_mutex_unlock(&scheduler->ctrl_mutex);
            printf("[Scheduler] Motor reanudado en tick %d.\n", tick);
        } else {
            pthread_mutex_unlock(&scheduler->ctrl_mutex);
            printf("[Scheduler] El motor ya se encuentra en ejecucion.\n");
        }
        return 0;
    }

    scheduler->running        = true;
    scheduler->paused         = false;
    scheduler->stop_requested = false;
    scheduler->clock_ticks    = 0;

    int rc = pthread_create(&scheduler->thread, NULL,
                            scheduler_thread_func, scheduler);
    if (rc != 0) {
        scheduler->running = false;
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        perror("[Scheduler] Error al crear hilo");
        return -1;
    }

    scheduler->thread_started = true;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);

    pthread_mutex_lock(&scheduler->policy_mutex);
    SchedulerPolicy policy = scheduler->policy;
    int quantum = scheduler->quantum;
    pthread_mutex_unlock(&scheduler->policy_mutex);

    pthread_mutex_lock(&scheduler->speed_mutex);
    int ms = scheduler->ms_per_tick;
    pthread_mutex_unlock(&scheduler->speed_mutex);

    printf("[Scheduler] Motor iniciado. Politica: %s | Quantum: %d | Velocidad: %d ms/tick.\n",
           policy_to_string(policy), quantum, ms);
    return 0;
}

void scheduler_pause(CpuScheduler* scheduler) {
    if (!scheduler) return;

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    if (!scheduler->running) {
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        printf("[Scheduler] El motor no esta en ejecucion.\n");
        return;
    }
    if (scheduler->paused) {
        int tick = scheduler->clock_ticks;
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        printf("[Scheduler] El motor ya esta pausado (tick %d).\n", tick);
        return;
    }
    scheduler->paused = true;
    int tick = scheduler->clock_ticks;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);
    printf("[Scheduler] Motor pausado en tick %d.\n", tick);
}

void scheduler_resume(CpuScheduler* scheduler) {
    if (!scheduler) return;

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    if (scheduler->paused) {
        scheduler->paused = false;
        int tick = scheduler->clock_ticks;
        pthread_cond_signal(&scheduler->ctrl_cond);
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        printf("[Scheduler] Motor reanudado en tick %d.\n", tick);
        return;
    }
    pthread_mutex_unlock(&scheduler->ctrl_mutex);
}

void scheduler_stop(CpuScheduler* scheduler) {
    if (!scheduler) return;

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    if (!scheduler->thread_started) {
        pthread_mutex_unlock(&scheduler->ctrl_mutex);
        return;
    }
    scheduler->stop_requested = true;
    scheduler->paused         = false;
    pthread_cond_signal(&scheduler->ctrl_cond);
    pthread_mutex_unlock(&scheduler->ctrl_mutex);

    printf("[Scheduler] Solicitud de detencion enviada.\n");
}

void scheduler_join(CpuScheduler* scheduler) {
    if (!scheduler) return;

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    bool started = scheduler->thread_started;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);
    if (!started) return;

    pthread_join(scheduler->thread, NULL);

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    scheduler->thread_started = false;
    int ticks = scheduler->clock_ticks;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);

    printf("[Scheduler] Hilo del motor finalizado. Ticks totales: %d.\n", ticks);
}

void scheduler_set_speed(CpuScheduler* scheduler, int ms) {
    if (!scheduler) return;

    if (ms < MIN_MS_PER_TICK) ms = MIN_MS_PER_TICK;
    if (ms > MAX_MS_PER_TICK) ms = MAX_MS_PER_TICK;

    pthread_mutex_lock(&scheduler->speed_mutex);
    scheduler->ms_per_tick = ms;
    pthread_mutex_unlock(&scheduler->speed_mutex);

    printf("[Scheduler] Velocidad ajustada a %d ms/tick.\n", ms);
}

void scheduler_set_policy(CpuScheduler* scheduler, SchedulerPolicy policy, int quantum) {
    if (!scheduler) return;
    if (quantum < 1) quantum = DEFAULT_QUANTUM;

    pthread_mutex_lock(&scheduler->policy_mutex);
    scheduler->policy  = policy;
    scheduler->quantum = quantum;
    pthread_mutex_unlock(&scheduler->policy_mutex);

    if (policy == POLICY_RR) {
        printf("[Scheduler] Politica: %s | Quantum: %d tick(s).\n",
               policy_to_string(policy), quantum);
    } else {
        printf("[Scheduler] Politica: %s.\n", policy_to_string(policy));
    }
}

SchedulerPolicy scheduler_get_policy(CpuScheduler* scheduler) {
    if (!scheduler) return POLICY_RR;

    pthread_mutex_lock(&scheduler->policy_mutex);
    SchedulerPolicy p = scheduler->policy;
    pthread_mutex_unlock(&scheduler->policy_mutex);
    return p;
}

int scheduler_get_tick(CpuScheduler* scheduler) {
    if (!scheduler) return -1;

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    int t = scheduler->clock_ticks;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);
    return t;
}

Process* scheduler_get_current(CpuScheduler* scheduler) {
    if (!scheduler) return NULL;

    pthread_mutex_lock(&scheduler->current_mutex);
    Process* p = scheduler->current_process;
    pthread_mutex_unlock(&scheduler->current_mutex);
    return p;
}

void scheduler_print_status(CpuScheduler* scheduler) {
    if (!scheduler) return;

    pthread_mutex_lock(&scheduler->ctrl_mutex);
    bool running = scheduler->running;
    bool paused  = scheduler->paused;
    int  ticks   = scheduler->clock_ticks;
    pthread_mutex_unlock(&scheduler->ctrl_mutex);

    pthread_mutex_lock(&scheduler->speed_mutex);
    int ms = scheduler->ms_per_tick;
    pthread_mutex_unlock(&scheduler->speed_mutex);

    pthread_mutex_lock(&scheduler->policy_mutex);
    SchedulerPolicy policy  = scheduler->policy;
    int             quantum = scheduler->quantum;
    pthread_mutex_unlock(&scheduler->policy_mutex);

    pthread_mutex_lock(&scheduler->current_mutex);
    Process* cur = scheduler->current_process;
    pthread_mutex_unlock(&scheduler->current_mutex);

    printf("==================================================\n");
    printf("MOTOR DE SCHEDULING - ESTADO\n");
    printf("==================================================\n");
    printf("Estado         : %s\n",
           !running ? "DETENIDO" : (paused ? "PAUSADO" : "ACTIVO"));
    printf("Politica       : %s\n", policy_to_string(policy));
    printf("Quantum        : %d tick(s)\n", quantum);
    printf("Tick actual    : %d\n", ticks);
    printf("ms por tick    : %d ms\n", ms);
    printf("Cola de listos : %d proceso(s)\n", queue_size(scheduler->ready_queue));
    if (cur) {
        printf("En CPU         : PID %d (%s) - restante: %d tick(s)\n",
               cur->pid, cur->name, cur->remaining_time);
    } else {
        printf("En CPU         : [IDLE]\n");
    }
    printf("==================================================\n");
}
