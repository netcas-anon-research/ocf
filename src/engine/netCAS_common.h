/*
 * netCAS common definitions header
 *
 * Contains shared data structures and constants used across netCAS modules
 */

#ifndef NETCAS_COMMON_H_
#define NETCAS_COMMON_H_

#include "ocf/ocf.h"

/* Performance monitoring constants */
#define RDMA_WINDOW_SIZE 20

/* Scale constants for split ratio (0-10000 where 10000 = 100%) */
#define SPLIT_RATIO_SCALE 10000 /* Scale factor for split ratio */
#define SPLIT_RATIO_MAX 10000   /* Maximum split ratio value */
#define SPLIT_RATIO_MIN 0       /* Minimum split ratio value */

/* Simple debug macro that can be used in any file */
#define NETCAS_DEBUG_LOG(cache, format, ...)                     \
    do                                                           \
    {                                                            \
        if (netCAS_debug)                                        \
        {                                                        \
            printk(KERN_INFO "[netCAS] " format, ##__VA_ARGS__); \
        }                                                        \
    } while (0)

/* Performance monitoring data structures */
struct rdma_metrics
{
    uint64_t latency;
    uint64_t throughput;
};

struct performance_metrics
{
    uint64_t rdma_latency;
    uint64_t rdma_throughput;
    uint64_t iops;
};

/* netCAS operation modes */
typedef enum
{
    NETCAS_MODE_IDLE = 0,
    NETCAS_MODE_WARMUP = 1,
    NETCAS_MODE_STABLE = 2,
    NETCAS_MODE_CONGESTION = 3,
    NETCAS_MODE_FAILURE = 4
} netCAS_mode_t;

#endif /* NETCAS_COMMON_H_ */