#include "common.h"
#include "pcb.h"
#include "process_queue.h"
#include "cpu_scheduler.h"
#include "mmu.h"
#include "cli.h"

static void on_process_complete(Process* proc, int finish_tick) {
    (void)proc;
    (void)finish_tick;
}

int main(void) {
    srand((unsigned int)time(NULL));

    ProcessQueue ready_queue;
    ProcessQueue pending_queue;
    ProcessQueue all_processes;

    queue_init(&ready_queue);
    queue_init(&pending_queue);
    queue_init(&all_processes);

    MMU mmu;
    mmu_init(&mmu);

    CpuScheduler scheduler;
    scheduler_init(&scheduler,
                   &ready_queue,
                   &pending_queue,
                   &all_processes,
                   &mmu,
                   on_process_complete);

    cli_run(&scheduler, &all_processes);

    scheduler_stop(&scheduler);
    scheduler_join(&scheduler);
    scheduler_destroy(&scheduler);

    mmu_destroy(&mmu);

    queue_destroy(&ready_queue);
    queue_destroy(&pending_queue);
    queue_destroy_with_processes(&all_processes);

    printf("[Main]: Sistema finalizado correctamente.\n");
    return 0;
}
