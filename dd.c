/**
 * deepfried_dd
 * CS 341 - Fall 2023
 */
#include "format.h"
#include <unistd.h>
#include <fcntl.h>
#include <limits.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <assert.h>
#include <stdbool.h>
#include <time.h>
#include <signal.h>

#define DEFAULT_NUM_BLOCKS LONG_MAX
#define DEFAULT_BLOCK_SIZE 512
#define DEFAULT_SKIP 0

void report();

extern int opterr;
extern char* optarg;
static bool reportPending = false;

typedef struct FileManager {
    char* input_file_name;
    char* output_file_name;
    FILE* input_file;
    FILE* output_file;
    long block_size;
    long total_blocks;
    long skip_start_input;
    long skip_start_output;
    size_t full_blocks_read;
    size_t full_blocks_copied;
    size_t part_blocks_read;
    size_t part_blocks_copied;
    size_t total_bytes_copied; 
    int state;
    struct timespec start;
    struct timespec end;
} FileManager;

static FileManager _manager;
static FileManager * manager = &_manager;

typedef struct MemBlock {
    void* block;
    size_t size;
} MemBlock;

void init_file_manager(FileManager* manager) {
    manager->input_file_name = NULL;
    manager->output_file_name = NULL;
    manager->input_file = NULL;
    manager->output_file = NULL;
    manager->block_size = DEFAULT_BLOCK_SIZE;
    manager->total_blocks = DEFAULT_NUM_BLOCKS;
    manager->skip_start_input = DEFAULT_SKIP;
    manager->skip_start_output = DEFAULT_SKIP;
    manager->full_blocks_read = 0;
    manager->full_blocks_copied = 0;
    manager->part_blocks_read = 0;
    manager->part_blocks_copied = 0;
    manager->total_bytes_copied = 0; 
    manager->state = 0;
}

void destroy_file_manager(FileManager* manager) {
    if(manager->input_file_name && manager->input_file) {
        fclose(manager->input_file);
    }
    if(manager->output_file_name && manager->output_file) {
        fclose(manager->output_file);
    }
}

void print_file_manager(FileManager* manager) {
    printf("Input File: %p\n", manager->input_file_name);
    printf("Output File: %p\n", manager->output_file_name);
    printf("Block Size: %ld\n", manager->block_size);
    printf("Total blocks: %ld\n", manager->total_blocks);
    printf("Skip Start Input: %ld\n", manager->skip_start_input);
    printf("Skip Start Output: %ld\n", manager->skip_start_output);
}

MemBlock* create_mem_block(size_t size) {
    MemBlock* mem_block = malloc(sizeof(MemBlock));
    if(size == 0) {
        mem_block->size = 0;
        mem_block->block = NULL;
    } else {
        mem_block->size = size;
        mem_block->block = malloc(size);
    }
    return mem_block;
}

void destroy_mem_block(MemBlock* block) {
    block->size = 0;
    free(block->block);
    free(block);
}

void cleanup(FileManager* manager, MemBlock* destination) {
    destroy_file_manager(manager);
    destroy_mem_block(destination);
}

void manage_prog_inputs(int argc, char** argv, FileManager* manager) {
    //assert(argc > 1);
    opterr = 0;
    int opt;
    //"i::o::b::c::p::k::";
    char* optstring = "i:xo:yb:zc:vp:dk:f";
    while((opt = getopt(argc, argv, optstring)) != -1) {
        opterr = 0;
        switch (opt) {
            case 'i':
                manager->input_file_name = optarg;
                break;
            case 'o':
                manager->output_file_name = optarg;
                break;
            case 'b':
                manager->block_size = atoi(optarg);
                if(manager->block_size <= 0) {
                    printf("-b must be > 0\n");
                    exit(EXIT_FAILURE);
                }
                break;    
            case 'c':
                manager->total_blocks = atoi(optarg);
                if(manager->total_blocks <= 0) {
                    printf("-c must be > 0\n");
                    exit(EXIT_FAILURE);
                }
                break;
            case 'p':
                manager->skip_start_input = atoi(optarg);
                if(manager->skip_start_input <= 0) {
                    printf("-p must be > 0\n");
                    exit(EXIT_FAILURE);
                }
                break;
            case 'k':
                manager->skip_start_output = atoi(optarg);
                if(manager->skip_start_output <= 0) {
                    printf("-k must be > 0\n");
                    exit(EXIT_FAILURE);
                }
                break;
            default:
                fprintf(stderr, "Usage: %s -i <input-file> -o <output-file> -b <blocksize> -c <blockcount> -p <input-skip-blocks> -k <output-skip-blocks>\n", argv[0]);
                exit(EXIT_FAILURE);
        }
    }
}

size_t read_block(FileManager* manager, MemBlock* block) {
    size_t num_read = 0;
    size_t num_just_read = 0;
    do
    {
        num_just_read = fread(&(block->block[num_read]), 1, manager->block_size - num_read, manager->input_file);
        if(num_just_read == 0) {
            // This is for both ferror and feof
            break;
        }
        num_read += num_just_read;
    } while (num_read < (size_t) manager->block_size);

    return num_read;
}

size_t write_block(FileManager* manager, MemBlock* block, size_t size) {
    size_t num_just_written = 0;
    size_t num_written = 0;
    do
    {
        num_just_written= fwrite(&(block->block[num_written]), 1, size - num_written, manager->output_file);
        if(num_just_written == 0) {
            break;
        }
        num_written += num_just_written;
    } while(num_written < size);
    return num_written;
}

void read_file_via_file_manager(FileManager* manager, MemBlock* destination) {
    clock_gettime(CLOCK_REALTIME, &manager->start);
    manager->state = 1;
    // Open input file either as stdin, or the filename.
    manager->input_file = stdin;
    if(manager->input_file_name) {
        manager->input_file = fopen(manager->input_file_name, "r");
        if(manager->input_file == NULL) {
            print_invalid_input(manager->input_file_name);
            cleanup(manager, destination);
            exit(EXIT_FAILURE);
        }
    }
    // Now seek forward skipping any skippable blocks
    if(manager->skip_start_input > 0 && fseek(manager->input_file, manager->block_size*manager->skip_start_input, SEEK_SET) != 0) {
        // If we can't fseek, we just read in and throw away the unneeded blocks.
        for(int junkBlockNum = 0; junkBlockNum < manager->skip_start_input; junkBlockNum++) {
            if(feof(manager->input_file) || ferror(manager->input_file))
                break;
            read_block(manager, destination);
        }
        if(ferror(manager->input_file)) {
            printf("Error reading input file\n");
            cleanup(manager, destination);
            exit(EXIT_FAILURE);
        }
    }

    // Open output and seek to the offset position if necessary. Not we either open for "w" which
    // truncates the file, or we open is "a" if we have to seek. Note there are some unclear behaviors
    // here.
    manager->output_file = stdout;
    if(manager->output_file_name) {
        if(manager->skip_start_output > 0) {
            manager->output_file = fopen(manager->output_file_name, "r+");
            long seekpos = manager->block_size * manager->skip_start_output;
            if(fseek(manager->output_file, seekpos, SEEK_SET) != 0) {
                printf("Seeking not allowed on %s\n", manager->output_file_name);
                cleanup(manager, destination);
                exit(EXIT_FAILURE);
            }
            // TODO the semantics when -k is beyond the end of the file are not clear.
            // In practice dd goes that many blocks OR to the end of the file which ever is earlier.
            // IF you fseek beyond that it makes a hole in the file, and this can'tbe fixed without
            // measuring the length of the output file.
            // Also, not clear is if input is shorter than the space in output beyond the -k blocks.
            // Again in practice dd truncates the output file at the end of the copied input file.
            // It isn't clear if that is correct or not, and probably would require tracking 
        }
        else
            manager->output_file = fopen(manager->output_file_name, "w");
        if(manager->output_file == NULL) {
            print_invalid_output(manager->output_file_name);
            cleanup(manager, destination);
            exit(EXIT_FAILURE);
        }
    }

    for(int i=0; i<manager->total_blocks; i++) {
        if(reportPending) {
            report();
            reportPending = false;
        }
        size_t size = read_block(manager, destination);
        if(size == 0 && feof(manager->input_file))
            break;
        else if(size == 0 && ferror(manager->input_file)) {
            printf("Error reading input file\n");
            cleanup(manager, destination);
            exit(EXIT_FAILURE);
        }
        if(size == (size_t)manager->block_size)
            manager->full_blocks_read++;
        else
            manager->part_blocks_read++;
        size = write_block(manager, destination, size);
        if(size == 0 && feof(manager->output_file))
            break; // Weird case -- maybe out of disk space?
        else if(size == 0 && ferror(manager->output_file)) {
            printf("Error reading input file\n");
            cleanup(manager, destination);
            exit(EXIT_FAILURE);
        }
        if(size == (size_t)manager->block_size)
            manager->full_blocks_copied++;
        else
            manager->part_blocks_copied++;
        manager->total_bytes_copied += size;
    }
    manager->state = 2;
    clock_gettime(CLOCK_REALTIME, &manager->end);
}

void report() {
    struct timespec  _now;
    struct timespec* now = & _now;
    struct timespec* start = &_now;
    clock_gettime(CLOCK_REALTIME, &_now); 
    if(manager->state == 1)
        start = &manager->start;
    if(manager->state == 2) {
        start = &manager->start;
        now = &manager->end;
    }
    double time_elapsed = (now->tv_sec - start->tv_sec) +
                            (now->tv_nsec -start-> tv_nsec) / 1000000000.0;

    print_status_report(
        manager->full_blocks_read,
        manager->part_blocks_read,
        manager->full_blocks_copied,
        manager->part_blocks_copied,
        manager->total_bytes_copied,
        time_elapsed);
}

void setReportPending() {
    reportPending = true;
}

int main(int argc, char **argv) {
    init_file_manager(manager);
    manage_prog_inputs(argc, argv, manager);
    signal(SIGUSR1, setReportPending);
    
    MemBlock* block = create_mem_block(manager->block_size);
    read_file_via_file_manager(manager, block);
    report();
    
    cleanup(manager, block);

    return 0;
}