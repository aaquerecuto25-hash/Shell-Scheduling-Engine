#include "mmu.h"
#include "page_table.h"

void mmu_init(MMU* mmu) {
    if (!mmu) return;

    for (int i = 0; i < TOTAL_FRAMES; i++) {
        mmu->frames[i].frame_id = i;
        mmu->frames[i].occupied = false;
        mmu->frames[i].pid      = -1;
        mmu->frames[i].page_num = -1;
    }

    mmu->policy             = REPL_FIFO;
    mmu->page_tables        = NULL;
    mmu->fault_log_head     = NULL;
    mmu->fault_log_tail     = NULL;
    mmu->total_refs         = 0;
    mmu->total_hits         = 0;
    mmu->total_faults       = 0;
    mmu->total_replacements = 0;

    pthread_mutex_init(&mmu->mutex, NULL);
}

void mmu_destroy(MMU* mmu) {
    if (!mmu) return;

    pthread_mutex_lock(&mmu->mutex);

    pt_destroy_all(mmu);

    PageFaultEvent* ev = mmu->fault_log_head;
    while (ev) {
        PageFaultEvent* next = ev->next;
        free(ev);
        ev = next;
    }
    mmu->fault_log_head = NULL;
    mmu->fault_log_tail = NULL;

    pthread_mutex_unlock(&mmu->mutex);
    pthread_mutex_destroy(&mmu->mutex);
}

void mmu_set_policy(MMU* mmu, ReplacementPolicy policy) {
    if (!mmu) return;

    pthread_mutex_lock(&mmu->mutex);
    mmu->policy = policy;
    pthread_mutex_unlock(&mmu->mutex);

    printf("[MMU]: Politica de reemplazo establecida a %s.\n",
           mmu_policy_to_string(policy));
}

ReplacementPolicy mmu_get_policy(MMU* mmu) {
    if (!mmu) return REPL_FIFO;

    pthread_mutex_lock(&mmu->mutex);
    ReplacementPolicy pol = mmu->policy;
    pthread_mutex_unlock(&mmu->mutex);
    return pol;
}

const char* mmu_policy_to_string(ReplacementPolicy policy) {
    switch (policy) {
        case REPL_FIFO: return "FIFO";
        case REPL_LRU:  return "LRU";
        default:        return "UNKNOWN";
    }
}

void mmu_release_process_frames(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return;

    pthread_mutex_lock(&mmu->mutex);

    for (int i = 0; i < TOTAL_FRAMES; i++) {
        if (mmu->frames[i].occupied && mmu->frames[i].pid == pid) {
            mmu->frames[i].occupied = false;
            mmu->frames[i].pid      = -1;
            mmu->frames[i].page_num = -1;
        }
    }

    PageTable* pt = mmu->page_tables;
    while (pt) {
        if (pt->pid == pid) {
            for (int p = 0; p < pt->total_pages; p++) {
                pt->entries[p].present        = 0;
                pt->entries[p].frame_id       = -1;
                pt->entries[p].load_tick      = -1;
                pt->entries[p].last_used_tick = -1;
                pt->entries[p].load_seq       = 0;
            }
            pt->resident_count = 0;
            break;
        }
        pt = pt->next;
    }

    pthread_mutex_unlock(&mmu->mutex);
}

void mmu_print_ram(MMU* mmu) {
    if (!mmu) return;

    pthread_mutex_lock(&mmu->mutex);

    int occupied_count = 0;
    for (int i = 0; i < TOTAL_FRAMES; i++) {
        if (mmu->frames[i].occupied) occupied_count++;
    }

    printf("\n==================================================\n");
    printf("MAPA DE MEMORIA PRINCIPAL (%d KB / %d Marcos de %d KB)\n",
           RAM_CAPACITY_KB, TOTAL_FRAMES, PAGE_SIZE_KB);
    printf("Politica de Reemplazo: %s | Conjunto Residente: %d marcos\n",
           mmu_policy_to_string(mmu->policy), MAX_RESIDENT_FRAMES);
    printf("==================================================\n");

    for (int i = 0; i < 4; i++) {
        int left  = i;
        int right = i + 4;
        char left_buf[40];
        char right_buf[40];

        if (mmu->frames[left].occupied) {
            snprintf(left_buf, sizeof(left_buf), "[PID %d - Pag %d]",
                     mmu->frames[left].pid, mmu->frames[left].page_num);
        } else {
            snprintf(left_buf, sizeof(left_buf), "[FREE]");
        }

        if (mmu->frames[right].occupied) {
            snprintf(right_buf, sizeof(right_buf), "[PID %d - Pag %d]",
                     mmu->frames[right].pid, mmu->frames[right].page_num);
        } else {
            snprintf(right_buf, sizeof(right_buf), "[FREE]");
        }

        printf("Marco %02d : %-20s Marco %02d : %s\n",
               left, left_buf, right, right_buf);
    }

    double usage_pct = ((double)occupied_count / TOTAL_FRAMES) * 100.0;
    printf("==================================================\n");
    printf("Marcos Ocupados: %d / %d (%.2f%%)\n\n",
           occupied_count, TOTAL_FRAMES, usage_pct);

    pthread_mutex_unlock(&mmu->mutex);
}
