#include "page_table.h"

PageTable* pt_find_by_pid_locked(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return NULL;

    PageTable* curr = mmu->page_tables;
    while (curr) {
        if (curr->pid == pid) {
            return curr;
        }
        curr = curr->next;
    }
    return NULL;
}

bool pt_exists(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return false;

    pthread_mutex_lock(&mmu->mutex);
    bool found = (pt_find_by_pid_locked(mmu, pid) != NULL);
    pthread_mutex_unlock(&mmu->mutex);
    return found;
}

bool pt_register_process(MMU* mmu, int pid, const char* name, int tam_kb, int burst_time) {
    if (!mmu || pid <= 0 || !name || tam_kb <= 0 || burst_time <= 0) {
        return false;
    }

    int total_pages = (tam_kb + PAGE_SIZE_KB - 1) / PAGE_SIZE_KB;

    PageTable* pt = (PageTable*)malloc(sizeof(PageTable));
    if (!pt) {
        perror("[MMU]: Error al asignar PageTable");
        return false;
    }

    pt->entries = (PageTableEntry*)malloc((size_t)total_pages * sizeof(PageTableEntry));
    if (!pt->entries) {
        perror("[MMU]: Error al asignar entradas de pagina");
        free(pt);
        return false;
    }

    pt->ref_string = (int*)malloc((size_t)burst_time * sizeof(int));
    if (!pt->ref_string) {
        perror("[MMU]: Error al asignar secuencia de referencias");
        free(pt->entries);
        free(pt);
        return false;
    }

    pt->pid = pid;
    strncpy(pt->process_name, name, MAX_NAME_LEN - 1);
    pt->process_name[MAX_NAME_LEN - 1] = '\0';
    pt->tam_kb         = tam_kb;
    pt->total_pages    = total_pages;
    pt->resident_count = 0;
    pt->load_counter   = 0;
    pt->ref_length     = burst_time;
    pt->next           = NULL;

    for (int i = 0; i < total_pages; i++) {
        pt->entries[i].logical_page   = i;
        pt->entries[i].frame_id       = -1;
        pt->entries[i].present        = 0;
        pt->entries[i].load_tick      = -1;
        pt->entries[i].last_used_tick = -1;
        pt->entries[i].load_seq       = 0;
    }

    for (int i = 0; i < burst_time; i++) {
        pt->ref_string[i] = rand() % total_pages;
    }

    pthread_mutex_lock(&mmu->mutex);

    if (!mmu->page_tables) {
        mmu->page_tables = pt;
    } else {
        PageTable* tail = mmu->page_tables;
        while (tail->next) {
            tail = tail->next;
        }
        tail->next = pt;
    }

    pthread_mutex_unlock(&mmu->mutex);
    return true;
}

void pt_print(MMU* mmu, int pid) {
    if (!mmu || pid <= 0) return;

    pthread_mutex_lock(&mmu->mutex);

    PageTable* pt = pt_find_by_pid_locked(mmu, pid);
    if (!pt) {
        pthread_mutex_unlock(&mmu->mutex);
        printf("[ERROR]: No existe tabla de paginas para el PID %d en la MMU.\n", pid);
        return;
    }

    ReplacementPolicy pol = mmu->policy;

    printf("\n=================================================================\n");
    printf("TABLA DE PAGINAS - Proceso: %s (PID: %d)\n", pt->process_name, pt->pid);
    printf("Tamano: %d KB | Total Paginas: %d | Marcos: %d/%d\n",
           pt->tam_kb, pt->total_pages, pt->resident_count, MAX_RESIDENT_FRAMES);
    printf("Secuencia Generada (%d ticks): [", pt->ref_length);
    for (int i = 0; i < pt->ref_length; i++) {
        printf("%d%s", pt->ref_string[i], (i < pt->ref_length - 1) ? ", " : "");
    }
    printf("]\n");
    printf("=================================================================\n");
    printf("Pag. Logica | Marco Fisico | Bit Presencia (P) | Info (Carga/Uso)\n");
    printf("-----------------------------------------------------------------\n");

    for (int i = 0; i < pt->total_pages; i++) {
        PageTableEntry* e = &pt->entries[i];
        char frame_buf[16];
        char info_buf[40];

        if (e->present == 1 && e->frame_id >= 0) {
            snprintf(frame_buf, sizeof(frame_buf), "%d", e->frame_id);
            if (pol == REPL_LRU) {
                snprintf(info_buf, sizeof(info_buf), "Ultimo uso: tick %d", e->last_used_tick);
            } else {
                snprintf(info_buf, sizeof(info_buf), "Tick carga: %d", e->load_tick);
            }
        } else {
            snprintf(frame_buf, sizeof(frame_buf), "-");
            snprintf(info_buf, sizeof(info_buf), "No cargada");
        }

        printf("%-11d | %-12s | %-17d | %s\n",
               e->logical_page, frame_buf, e->present, info_buf);
    }
    printf("=================================================================\n\n");

    pthread_mutex_unlock(&mmu->mutex);
}

void pt_destroy_all(MMU* mmu) {
    if (!mmu) return;

    PageTable* curr = mmu->page_tables;
    while (curr) {
        PageTable* next = curr->next;
        free(curr->entries);
        free(curr->ref_string);
        free(curr);
        curr = next;
    }
    mmu->page_tables = NULL;
}
