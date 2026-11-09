/*
 * Licensed to Systerel under one or more contributor license
 * agreements. See the NOTICE file distributed with this work
 * for additional information regarding copyright ownership.
 * Systerel licenses this file to you under the Apache
 * License, Version 2.0 (the "License"); you may not use this
 * file except in compliance with the License. You may obtain
 * a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#ifndef SOPC_EVENT_HELPERS_H
#define SOPC_EVENT_HELPERS_H

#include <stdbool.h>

#include "sopc_async_queue.h"
#include "sopc_event_handler.h"

void WaitEvent(SOPC_AsyncQueue* queue, void** event);

/**
 * \brief Waits for the next event of a queue, as WaitEvent but with a given timeout.
 *        Asserts on timeout.
 *
 * \param queue      Queue of the event
 * \param[out] event The dequeued event
 * \param timeoutMs  Maximum wait duration in milliseconds
 */
void WaitEventTimeout(SOPC_AsyncQueue* queue, void** event, uint32_t timeoutMs);
bool CheckEvent(const char* event_type,
                SOPC_LooperEvent* event,
                int32_t expected_event,
                uint32_t expected_id,
                uintptr_t expected_aux);

bool CheckEventAllParams(const char* event_type,
                         SOPC_LooperEvent* event,
                         int32_t expected_event,
                         uint32_t expected_id,
                         uintptr_t expected_param,
                         uintptr_t expected_aux);

#endif
