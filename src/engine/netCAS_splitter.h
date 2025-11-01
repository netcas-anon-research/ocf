/*
 * Copyright(c) 2012-2021 Intel Corporation
 * SPDX-License-Identifier: BSD-3-Clause
 */

#ifndef __OCF_ENGINE_NETCAS_SPLITTER_H__
#define __OCF_ENGINE_NETCAS_SPLITTER_H__

#include "ocf/ocf.h"
#include "netCAS_common.h"

/**
 * @brief Decide whether to send request to cache or backend
 * @param req The OCF request
 * @return true if request should go to backend, false for cache
 */
bool netcas_should_send_to_backend(struct ocf_request *req);

/**
 * @brief Update the optimal split ratio based on current conditions
 * @param req The OCF request (for context)
 */
void netcas_update_split_ratio(struct ocf_request *req);

/**
 * @brief Initialize the netcas splitter
 */
void netcas_splitter_init(void);

/**
 * @brief Reset all splitter statistics (useful for testing or reconfiguration)
 */
void netcas_reset_splitter(void);

/**
 * @brief Set debug level for the splitter module
 * @param debug_level 0 to disable debug logging, 1 to enable
 */
void netcas_set_debug(int debug_level);

/**
 * @brief Set the splitter mode (WRR or RANDOM)
 * @param wrr_mode true for WRR, false for RANDOM
 */
void netcas_set_splitter_mode(bool wrr_mode);

/**
 * @brief Get the current splitter mode
 * @return true for WRR, false for RANDOM
 */
bool netcas_get_splitter_mode(void);

/**
 * @brief WRR implementation of the splitter decision function
 * @param req The OCF request
 * @return true if request should go to backend, false for cache
 */
bool netcas_should_send_to_backend_wrr(struct ocf_request *req);

/**
 * @brief RANDOM implementation of the splitter decision function
 * @param req The OCF request
 * @return true if request should go to backend, false for cache
 */
bool netcas_should_send_to_backend_random(struct ocf_request *req);

#endif /* __OCF_ENGINE_NETCAS_SPLITTER_H__ */