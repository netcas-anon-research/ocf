/*
netCAS monitor module
*/

#include "ocf/ocf.h"
#include "../ocf_cache_priv.h"
#include "netCAS_monitor.h"
#include "netCAS_common.h"
#include "engine_debug.h"
#include <linux/fs.h>
#include <linux/kernel.h>
#include <linux/uaccess.h>
#include <linux/sched.h>
#include <linux/spinlock.h>

// Define UINT64_MAX if not available
#ifndef UINT64_MAX
#define UINT64_MAX ((uint64_t)-1)
#endif

// Constants
const uint64_t REQUEST_BLOCK_SIZE = 64;
static const char *CAS_STAT_FILE = "/sys/block/cas1-1/stat";

// Static variables for OpenCAS stats
static uint64_t prev_reads_from_core = 0;
static uint64_t prev_reads_from_cache = 0;
static bool opencas_stats_initialized = false;

// Static variables for disk stats
static uint64_t prev_reads = 0, prev_writes = 0;
static bool disk_stats_initialized = false;

// Debug flag for this file - can be set to 0 or 1
static int netCAS_debug = 0;

// Function to set debug level for this file
void netcas_monitor_set_debug(int debug_level)
{
    netCAS_debug = debug_level;
}

// Local debug macro that uses this file's debug flag
#define NETCAS_MONITOR_DEBUG_LOG(cache, format, ...) \
    NETCAS_DEBUG_LOG(cache, format, ##__VA_ARGS__)

/* Synchronization for prev_* state */
static DEFINE_SPINLOCK(monitor_lock);

uint64_t measure_iops_using_opencas_stats(struct ocf_request *req, uint64_t elapsed_time /* ms */)
{
    uint64_t reads_from_core = 0;
    uint64_t reads_from_cache = 0;
    uint64_t curr_IO = 0;
    uint64_t curr_IOPS = 0;

    struct ocf_stats_core stats;
    if (ocf_core_get_stats(req->core, &stats) != 0)
    {
        // Failed to get stats, return 0 or error code
        return 0;
    }

    reads_from_cache = stats.cache_volume.read;
    reads_from_core = stats.core_volume.read;

    if (!opencas_stats_initialized)
    {
        prev_reads_from_core = reads_from_core;
        prev_reads_from_cache = reads_from_cache;
        opencas_stats_initialized = true;
        return 0; // Not enough data to calculate IOPS yet
    }

    curr_IO = (reads_from_core - prev_reads_from_core) + (reads_from_cache - prev_reads_from_cache);

    prev_reads_from_core = reads_from_core;
    prev_reads_from_cache = reads_from_cache;

    // Convert to IOPS per second (assuming elapsed_time is in ms)
    curr_IOPS = (elapsed_time > 0) ? (curr_IO / REQUEST_BLOCK_SIZE) / elapsed_time : 0;

    return curr_IOPS;
}

uint64_t measure_iops_using_disk_stats(uint64_t elapsed_time /* ms */)
{
    struct file *cas_file;
    uint64_t reads = 0, writes = 0;
    uint64_t delta_reads, delta_writes, iops = 0;
    static char cas_buf[1024];
    char *buf_ptr, *token;
    uint64_t count, read_bytes;
    mm_segment_t old_fs;
    uint64_t actual_elapsed_time;
    bool parsed_reads_ok = false;
    bool parsed_writes_ok = false;
    loff_t pos = 0; /* Always read from offset 0 to avoid partial reads due to f_pos */

    /* Prepare for kernel file operations */
    old_fs = get_fs();
    set_fs(KERNEL_DS);

    /* Open CAS stat file */
    cas_file = filp_open(CAS_STAT_FILE, O_RDONLY, 0);
    if (IS_ERR(cas_file))
    {
        NETCAS_MONITOR_DEBUG_LOG(NULL, "disk_stats - Failed to open CAS file: %ld", PTR_ERR(cas_file));
        set_fs(old_fs);
        return 0;
    }

    /* Read CAS stats */
    memset(cas_buf, 0, sizeof(cas_buf));
    read_bytes = kernel_read(cas_file, cas_buf, sizeof(cas_buf) - 1, &pos);
    if (read_bytes <= 0)
    {
        NETCAS_MONITOR_DEBUG_LOG(NULL, "disk_stats - Failed to read CAS file: %llu", read_bytes);
        filp_close(cas_file, NULL);
        set_fs(old_fs);
        return 0;
    }
    cas_buf[read_bytes] = '\0';

    /* Close file and restore fs */
    filp_close(cas_file, NULL);
    set_fs(old_fs);

    /* Use the provided elapsed_time since timing is now controlled at the splitter level */
    actual_elapsed_time = elapsed_time;

    /* Parse CAS stats */
    buf_ptr = cas_buf;
    while (*buf_ptr == ' ')
        buf_ptr++;

    // Debug: print the raw data
    NETCAS_MONITOR_DEBUG_LOG(NULL, "Raw disk stats: %s", cas_buf);

    for (count = 0; count < 14; ++count) // Read up to 14 fields (we need at least field 0)
    {
        token = buf_ptr;
        while (*buf_ptr != ' ' && *buf_ptr != '\0')
            buf_ptr++;
        if (*buf_ptr == '\0')
            break;
        *buf_ptr++ = '\0';
        while (*buf_ptr == ' ')
            buf_ptr++;

        if (count == 0) // Field 0: reads completed
        {
            if (kstrtoull(token, 10, &reads))
            {
                NETCAS_MONITOR_DEBUG_LOG(NULL, "Failed to parse reads field: %s", token);
                parsed_reads_ok = false;
                break;
            }
            NETCAS_MONITOR_DEBUG_LOG(NULL, "Parsed reads: %llu", reads);
            parsed_reads_ok = true;
        }
        else if (count == 4) // Field 4: writes completed (optional)
        {
            if (kstrtoull(token, 10, &writes))
            {
                NETCAS_MONITOR_DEBUG_LOG(NULL, "Failed to parse writes field: %s", token);
                parsed_writes_ok = false;
                break;
            }
            NETCAS_MONITOR_DEBUG_LOG(NULL, "Parsed writes: %llu", writes);
            parsed_writes_ok = true;
        }
    }

    /* If we could not parse reads, skip this sample entirely */
    if (!parsed_reads_ok)
    {
        NETCAS_MONITOR_DEBUG_LOG(NULL, "Skipping sample due to invalid reads parse");
        return 0;
    }

    /* Calculate deltas with wrap/reset handling under lock */
    {
        unsigned long flags;
        spin_lock_irqsave(&monitor_lock, flags);

        if (!disk_stats_initialized)
        {
            prev_reads = reads;
            prev_writes = writes;
            disk_stats_initialized = true;
            spin_unlock_irqrestore(&monitor_lock, flags);
            NETCAS_MONITOR_DEBUG_LOG(NULL, "Initialized disk stats - reads: %llu, writes: %llu", reads, writes);
            return 0;
        }

        /* Handle counter reset or wrap: if current < previous, treat as reset and take delta as current */
        if (reads < prev_reads)
        {
            delta_reads = reads;
        }
        else
        {
            delta_reads = reads - prev_reads;
        }

        /* Writes are optional; compute similarly if parsed, otherwise keep previous */
        if (parsed_writes_ok)
        {
            if (writes < prev_writes)
            {
                delta_writes = writes;
            }
            else
            {
                delta_writes = writes - prev_writes;
            }
            prev_writes = writes;
        }
        else
        {
            delta_writes = 0;
        }

        prev_reads = reads;
        spin_unlock_irqrestore(&monitor_lock, flags);
    }

    NETCAS_MONITOR_DEBUG_LOG(NULL, "Current reads: %llu, prev_reads: %llu, delta_reads: %llu",
                             reads, prev_reads, delta_reads);
    NETCAS_MONITOR_DEBUG_LOG(NULL, "Current writes: %llu, prev_writes: %llu, delta_writes: %llu",
                             writes, prev_writes, delta_writes);

    /* Update previous values */
    prev_reads = reads;
    prev_writes = writes;

    /* Debug output */
    NETCAS_MONITOR_DEBUG_LOG(NULL, "Delta reads: %llu, Delta writes: %llu, Elapsed time: %llu ms",
                             delta_reads, delta_writes, elapsed_time);

    /* Calculate IOPS using reads only (ops per second) */
    if (actual_elapsed_time > 0)
    {
        uint64_t total_ops = delta_reads; // use reads only
        if (total_ops > (UINT64_MAX / 1000))
        {
            iops = UINT64_MAX; /* Cap on absurd spikes */
        }
        else
        {
            iops = (total_ops * 1000) / actual_elapsed_time;
        }

        NETCAS_MONITOR_DEBUG_LOG(NULL, "Calculated IOPS (reads only, per sec): %llu (delta_reads=%llu, elapsed_ms=%llu)",
                                 iops, delta_reads, elapsed_time);
    }
    else
    {
        NETCAS_MONITOR_DEBUG_LOG(NULL, "Actual elapsed time is 0, cannot calculate IOPS");
    }

    return iops;
}

struct rdma_metrics read_rdma_metrics(void)
{
    struct file *latency_file, *throughput_file;
    char buffer[32];
    uint64_t read_bytes;
    mm_segment_t old_fs;
    loff_t pos = 0; /* Always read from offset 0 to avoid partial reads due to f_pos */
    struct rdma_metrics metrics = {0, 0};

    /* Prepare for kernel file operations */
    old_fs = get_fs();
    set_fs(KERNEL_DS);

    /* Read latency */
    latency_file = filp_open("/sys/kernel/rdma_metrics/latency", O_RDONLY, 0);
    if (!IS_ERR(latency_file))
    {
        memset(buffer, 0, sizeof(buffer));
        pos = 0; /* reset file offset before each read */
        read_bytes = kernel_read(latency_file, buffer, sizeof(buffer) - 1, &pos);
        if (read_bytes > 0)
        {
            buffer[read_bytes] = '\0';
            if (kstrtoull(buffer, 10, &metrics.latency))
            {
                NETCAS_MONITOR_DEBUG_LOG(NULL, "Failed to parse RDMA latency");
            }
        }
        filp_close(latency_file, NULL);
    }
    else
    {
        NETCAS_MONITOR_DEBUG_LOG(NULL, "Failed to open RDMA latency file: %ld", PTR_ERR(latency_file));
    }

    /* Read throughput */
    throughput_file = filp_open("/sys/kernel/rdma_metrics/throughput", O_RDONLY, 0);
    if (!IS_ERR(throughput_file))
    {
        memset(buffer, 0, sizeof(buffer));
        pos = 0; /* reset file offset before each read */
        read_bytes = kernel_read(throughput_file, buffer, sizeof(buffer) - 1, &pos);
        if (read_bytes > 0)
        {
            buffer[read_bytes] = '\0';
            if (kstrtoull(buffer, 10, &metrics.throughput))
            {
                NETCAS_MONITOR_DEBUG_LOG(NULL, "Failed to parse RDMA throughput");
            }
        }
        filp_close(throughput_file, NULL);
    }
    else
    {
        NETCAS_MONITOR_DEBUG_LOG(NULL, "Failed to open RDMA throughput file: %ld", PTR_ERR(throughput_file));
    }

    /* Restore fs */
    set_fs(old_fs);

    return metrics;
}

struct performance_metrics measure_performance(uint64_t elapsed_time)
{
    struct performance_metrics metrics = {0, 0, 0};
    struct rdma_metrics rdma_metrics = {0, 0};

    // 1. Measure IOPS
    // metrics.opencas_iops = measure_iops_using_opencas_stats(req, elapsed_time);
    metrics.iops = measure_iops_using_disk_stats(elapsed_time);

    NETCAS_MONITOR_DEBUG_LOG(NULL, "IOPS: %llu", metrics.iops);
    // 2. Read RDMA metrics
    rdma_metrics = read_rdma_metrics();
    metrics.rdma_latency = rdma_metrics.latency;

    metrics.rdma_throughput = rdma_metrics.throughput;

    return metrics;
}