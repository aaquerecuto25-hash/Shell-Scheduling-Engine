#ifndef MMU_H
#define MMU_H

#include "common.h" 
#include "pcb.h"   


#define RAM_CAPACITY_KB      64 
#define PAGE_SIZE_KB          8 
#define TOTAL_FRAMES          (RAM_CAPACITY_KB / PAGE_SIZE_KB) 
#define MAX_RESIDENT_FRAMES   3 

typedef enum {
    REPL_FIFO, 
    REPL_LRU   
} ReplacementPolicy;

typedef struct {
    int frame_id;  
    bool occupied; 
    int pid;      
    int page_num;  
} Frame;

typedef struct {
    int logical_page;   
    int frame_id;       
    int present;        
    int load_tick;      
    int last_used_tick; 
    unsigned long load_seq; 
} PageTableEntry;

typedef struct PageTable {
    int pid;                          
    char process_name[MAX_NAME_LEN];  
    int tam_kb;                       
    int total_pages;                  
    int resident_count;               
    unsigned long load_counter;       
    PageTableEntry* entries;          
    int* ref_string;                  
    int ref_length;                   
    struct PageTable* next;           
} PageTable;

typedef struct PageFaultEvent {
    int tick;                         
    int pid;                          
    char process_name[MAX_NAME_LEN];  
    int page_num;                     
    bool is_hit;                      
    int frame_id;                     
    bool had_replacement;             
    int victim_page;                  
    int victim_frame;                 
    ReplacementPolicy policy_used;    
    struct PageFaultEvent* next;      
} PageFaultEvent;

typedef struct {
    Frame frames[TOTAL_FRAMES];       
    ReplacementPolicy policy;         
    PageTable* page_tables;           
    PageFaultEvent* fault_log_head;   
    PageFaultEvent* fault_log_tail;   
    int total_refs;                   
    int total_hits;                   
    int total_faults;                 
    int total_replacements;           
    pthread_mutex_t mutex;            
} MMU;

void mmu_init(MMU* mmu);

void mmu_destroy(MMU* mmu);

void mmu_set_policy(MMU* mmu, ReplacementPolicy policy);

ReplacementPolicy mmu_get_policy(MMU* mmu);

const char* mmu_policy_to_string(ReplacementPolicy policy);

void mmu_release_process_frames(MMU* mmu, int pid);

void mmu_print_ram(MMU* mmu);

#endif