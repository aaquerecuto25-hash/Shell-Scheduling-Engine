#ifndef PAGE_TABLE_H
#define PAGE_TABLE_H

#include "mmu.h"

bool pt_register_process(MMU* mmu, int pid, const char* name, int tam_kb, int burst_time);

PageTable* pt_find_by_pid_locked(MMU* mmu, int pid);

bool pt_exists(MMU* mmu, int pid);

void pt_print(MMU* mmu, int pid);

void pt_destroy_all(MMU* mmu);

#endif
