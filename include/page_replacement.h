#ifndef PAGE_REPLACEMENT_H
#define PAGE_REPLACEMENT_H

#include "mmu.h"
#include "page_table.h"

bool mmu_access_page(MMU* mmu, int pid, int ref_index, int current_tick);

int repl_select_victim_fifo(const PageTable* pt);

int repl_select_victim_lru(const PageTable* pt);

void mmu_print_pagefaults(MMU* mmu);

#endif
