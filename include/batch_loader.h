#ifndef BATCH_LOADER_H
#define BATCH_LOADER_H

#include "common.h"
#include "pcb.h"
#include "process_queue.h"
#include "mmu.h"
#include "page_table.h"

int batch_load_file(const char* filepath,
                    ProcessQueue* ready_queue,
                    ProcessQueue* pending_queue,
                    ProcessQueue* all_processes_queue,
                    MMU* mmu,
                    int current_tick);

#endif
