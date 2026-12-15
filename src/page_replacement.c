#include "page_replacement.h"

static int find_free_frame_locked(const MMU* mmu) {
    for (int i = 0; i < TOTAL_FRAMES; i++) {
        if (!mmu->frames[i].occupied) {
            return i;
        }
    }
    return -1;
}

static void append_fault_event_locked(MMU* mmu,
                                      int tick,
                                      const PageTable* pt,
                                      int page_num,
                                      bool is_hit,
                                      int frame_id,
                                      bool had_replacement,
                                      int victim_page,
                                      int victim_frame) {
    PageFaultEvent* ev = (PageFaultEvent*)malloc(sizeof(PageFaultEvent));
    if (!ev) return;

    ev->tick            = tick;
    ev->pid             = pt->pid;
    strncpy(ev->process_name, pt->process_name, MAX_NAME_LEN - 1);
    ev->process_name[MAX_NAME_LEN - 1] = '\0';
    ev->page_num        = page_num;
    ev->is_hit          = is_hit;
    ev->frame_id        = frame_id;
    ev->had_replacement = had_replacement;
    ev->victim_page     = victim_page;
    ev->victim_frame    = victim_frame;
    ev->policy_used     = mmu->policy;
    ev->next            = NULL;

    if (!mmu->fault_log_head) {
        mmu->fault_log_head = ev;
        mmu->fault_log_tail = ev;
    } else {
        mmu->fault_log_tail->next = ev;
        mmu->fault_log_tail = ev;
    }
}

int repl_select_victim_fifo(const PageTable* pt) {
    if (!pt || !pt->entries) return -1;

    int victim = -1;
    for (int i = 0; i < pt->total_pages; i++) {
        const PageTableEntry* e = &pt->entries[i];
        if (e->present != 1) continue;

        if (victim == -1) {
            victim = i;
        } else {
            const PageTableEntry* best = &pt->entries[victim];
            if (e->load_tick < best->load_tick ||
                (e->load_tick == best->load_tick && e->load_seq < best->load_seq)) {
                victim = i;
            }
        }
    }
    return victim;
}

int repl_select_victim_lru(const PageTable* pt) {
    if (!pt || !pt->entries) return -1;

    int victim = -1;
    for (int i = 0; i < pt->total_pages; i++) {
        const PageTableEntry* e = &pt->entries[i];
        if (e->present != 1) continue;

        if (victim == -1) {
            victim = i;
        } else {
            const PageTableEntry* best = &pt->entries[victim];
            if (e->last_used_tick < best->last_used_tick ||
                (e->last_used_tick == best->last_used_tick && e->load_seq < best->load_seq)) {
                victim = i;
            }
        }
    }
    return victim;
}

bool mmu_access_page(MMU* mmu, int pid, int ref_index, int current_tick) {
    if (!mmu || pid <= 0 || ref_index < 0) return false;

    pthread_mutex_lock(&mmu->mutex);

    PageTable* pt = pt_find_by_pid_locked(mmu, pid);
    if (!pt || ref_index >= pt->ref_length) {
        pthread_mutex_unlock(&mmu->mutex);
        return false;
    }

    int page = pt->ref_string[ref_index];
    if (page < 0 || page >= pt->total_pages) {
        pthread_mutex_unlock(&mmu->mutex);
        return false;
    }

    PageTableEntry* entry = &pt->entries[page];
    mmu->total_refs++;

    if (entry->present == 1) {
        mmu->total_hits++;
        entry->last_used_tick = current_tick;
        append_fault_event_locked(mmu, current_tick, pt, page, true,
                                  entry->frame_id, false, -1, -1);
        pthread_mutex_unlock(&mmu->mutex);
        return true;
    }

    mmu->total_faults++;

    int free_frame = -1;
    if (pt->resident_count < MAX_RESIDENT_FRAMES) {
        free_frame = find_free_frame_locked(mmu);
    }

    if (free_frame >= 0) {
        mmu->frames[free_frame].occupied = true;
        mmu->frames[free_frame].pid      = pid;
        mmu->frames[free_frame].page_num = page;

        pt->load_counter++;
        entry->present        = 1;
        entry->frame_id       = free_frame;
        entry->load_tick      = current_tick;
        entry->last_used_tick = current_tick;
        entry->load_seq       = pt->load_counter;
        pt->resident_count++;

        append_fault_event_locked(mmu, current_tick, pt, page, false,
                                  free_frame, false, -1, -1);
        pthread_mutex_unlock(&mmu->mutex);
        return true;
    }

    int victim_page = -1;
    if (mmu->policy == REPL_LRU) {
        victim_page = repl_select_victim_lru(pt);
    } else {
        victim_page = repl_select_victim_fifo(pt);
    }

    if (victim_page < 0) {
        append_fault_event_locked(mmu, current_tick, pt, page, false,
                                  -1, false, -1, -1);
        pthread_mutex_unlock(&mmu->mutex);
        return false;
    }

    PageTableEntry* victim_entry = &pt->entries[victim_page];
    int target_frame = victim_entry->frame_id;

    victim_entry->present        = 0;
    victim_entry->frame_id       = -1;
    victim_entry->load_tick      = -1;
    victim_entry->last_used_tick = -1;
    victim_entry->load_seq       = 0;

    mmu->frames[target_frame].occupied = true;
    mmu->frames[target_frame].pid      = pid;
    mmu->frames[target_frame].page_num = page;

    pt->load_counter++;
    entry->present        = 1;
    entry->frame_id       = target_frame;
    entry->load_tick      = current_tick;
    entry->last_used_tick = current_tick;
    entry->load_seq       = pt->load_counter;

    mmu->total_replacements++;
    append_fault_event_locked(mmu, current_tick, pt, page, false,
                              target_frame, true, victim_page, target_frame);

    pthread_mutex_unlock(&mmu->mutex);
    return true;
}

void mmu_print_pagefaults(MMU* mmu) {
    if (!mmu) return;

    pthread_mutex_lock(&mmu->mutex);

    printf("\nHISTORIAL DE FALLOS DE PAGINA Y REEMPLAZOS:\n");
    if (!mmu->fault_log_head) {
        printf("[Sin accesos a memoria registrados aun]\n");
    } else {
        PageFaultEvent* ev = mmu->fault_log_head;
        while (ev) {
            if (ev->is_hit) {
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE HIT   -> En Marco %d\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num, ev->frame_id);
            } else if (ev->had_replacement) {
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE FAULT (Cuota llena) -> REEMPLAZO\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num);
                printf("  %s: Sale Pag %d (Marco %d), Entra Pag %d\n",
                       mmu_policy_to_string(ev->policy_used),
                       ev->victim_page, ev->victim_frame, ev->page_num);
            } else if (ev->frame_id >= 0) {
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE FAULT -> Asignado Marco %d\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num, ev->frame_id);
            } else {
                printf("[Tick %d] PID %d (%s) -> Ref Pag %d : PAGE FAULT -> Sin marcos libres en RAM\n",
                       ev->tick, ev->pid, ev->process_name, ev->page_num);
            }
            ev = ev->next;
        }
    }

    double hit_pct   = (mmu->total_refs > 0) ? ((double)mmu->total_hits   / mmu->total_refs) * 100.0 : 0.0;
    double fault_pct = (mmu->total_refs > 0) ? ((double)mmu->total_faults / mmu->total_refs) * 100.0 : 0.0;

    printf("\nRESUMEN DE MEMORIA:\n");
    printf("- Total Referencias  : %d\n", mmu->total_refs);
    printf("- Page Hits          : %d (%.1f%%)\n", mmu->total_hits, hit_pct);
    printf("- Page Faults        : %d (%.1f%%)\n", mmu->total_faults, fault_pct);
    printf("- Total Reemplazos   : %d\n\n", mmu->total_replacements);

    pthread_mutex_unlock(&mmu->mutex);
}
