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

#include "libs2opc_common_config.h"

#include <stdio.h>
#include <string.h>

#include "libs2opc_common_internal.h"
#include "sopc_assert.h"
#include "sopc_atomic.h"
#include "sopc_helper_string.h"
#include "sopc_logger.h"
#include "sopc_mem_alloc.h"
#include "sopc_mutexes.h"
#include "sopc_sk_scheduler.h"
#include "sopc_toolkit_config.h"
#include "sopc_toolkit_config_internal.h"

/* Internal configuration structure and functions */
static void SOPC_Helper_ComEventCb(SOPC_App_Com_Event event, uint32_t IdOrStatus, void* param, uintptr_t helperContext);

/**
 * \brief Structure to define the thread configuration for the S2OPC library threads.
 */
typedef struct SOPC_Helper_ThreadsConfig
{
    bool threadCustomConfigEnabled[SOPC_THREAD_COMPONENT_MAX];
    SOPC_CustomThreadProperties threadComponentConfig[SOPC_THREAD_COMPONENT_MAX];
} SOPC_Helper_ThreadsConfig;

// The global helper config variable (singleton), it shall not be accessed outside of wrapper code
typedef struct SOPC_Helper_Config
{
    // Flag atomically set when the structure is initialized during call to SOPC_ServerConfigHelper_Initialize
    // and singleton config is initialized
    int32_t initialized;

    // Toolkit configuration structure
    SOPC_S2OPC_Config config;

    // Guarantee no parallel use/def of callbacks
    SOPC_Mutex callbacksMutex;

    // The client communication events handler
    SOPC_ComEvent_Fct* clientComEventCb;
    // Number of client communication events handler calls in progress (access requires callbacksMutex)
    uint32_t clientComEventCalls;
    // Signaled when no client communication events handler call is in progress anymore
    SOPC_Condition clientComEventCallsCond;
    // The server communication events handler
    SOPC_ComEvent_Fct* serverComEventCb;

    // The thread configuration
    SOPC_Helper_ThreadsConfig threadsConfig;

} SOPC_Helper_Config;

static SOPC_Helper_Config sopc_helper_config = {.initialized = (int32_t) false};

static void SOPC_Internal_PropagateThreadConfiguration(void)
{
    for (SOPC_Toolkit_ThreadComponent component = SOPC_TOOLKIT_THREAD_EVENT_TIMER;
         component < SOPC_TOOLKIT_THREAD_COMPONENT_COUNT; component++)
    {
        if (sopc_helper_config.threadsConfig.threadCustomConfigEnabled[component])
        {
            const SOPC_CustomThreadProperties* props =
                &sopc_helper_config.threadsConfig.threadComponentConfig[component];
            SOPC_ToolkitInternal_SetThreadProperties(component, props->priority, props->cpuAffinity);
        }
    }

    if (sopc_helper_config.threadsConfig.threadCustomConfigEnabled[SOPC_THREAD_COMPONENT_SK_SCHEDULER])
    {
        const SOPC_CustomThreadProperties* props =
            &sopc_helper_config.threadsConfig.threadComponentConfig[SOPC_THREAD_COMPONENT_SK_SCHEDULER];
        SOPC_SKscheduler_SetThreadProperties(props->priority, props->cpuAffinity);
    }
}

void SOPC_Helper_GetThreadProperties(SOPC_CommonHelper_ThreadComponentEnum threadComponent,
                                     int* priority,
                                     int* cpuAffinity)
{
    if (NULL != priority)
    {
        *priority = 0;
    }
    if (NULL != cpuAffinity)
    {
        *cpuAffinity = -1;
    }

    if (NULL == priority || NULL == cpuAffinity || threadComponent < 0 || threadComponent >= SOPC_THREAD_COMPONENT_MAX)
    {
        return;
    }

    if (sopc_helper_config.threadsConfig.threadCustomConfigEnabled[threadComponent])
    {
        *priority = sopc_helper_config.threadsConfig.threadComponentConfig[threadComponent].priority;
        *cpuAffinity = sopc_helper_config.threadsConfig.threadComponentConfig[threadComponent].cpuAffinity;
    }
}

SOPC_Looper* SOPC_Helper_CreateLooperForComponent(const char* threadName,
                                                  SOPC_CommonHelper_ThreadComponentEnum threadComponent)
{
    int priority = 0;
    int cpuAffinity = -1;

    SOPC_Helper_GetThreadProperties(threadComponent, &priority, &cpuAffinity);
    return SOPC_Looper_CreatePrioritized(threadName, priority, cpuAffinity);
}

SOPC_ReturnStatus SOPC_CommonHelper_SetThreadConfiguration(SOPC_CommonHelper_ThreadComponentEnum threadComponent,
                                                           const SOPC_CustomThreadProperties* threadConfig)
{
    if (SOPC_Atomic_Int_Get(&sopc_helper_config.initialized))
    {
        return SOPC_STATUS_INVALID_STATE;
    }

    if (threadComponent < 0 || threadComponent >= SOPC_THREAD_COMPONENT_MAX)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }

    if (NULL == threadConfig)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }

    if (sopc_helper_config.threadsConfig.threadCustomConfigEnabled[threadComponent])
    {
        return SOPC_STATUS_INVALID_STATE;
    }

    sopc_helper_config.threadsConfig.threadComponentConfig[threadComponent] = *threadConfig;
    sopc_helper_config.threadsConfig.threadCustomConfigEnabled[threadComponent] = true;

    return SOPC_STATUS_OK;
}

SOPC_S2OPC_Config* SOPC_CommonHelper_GetConfiguration(void)
{
    return &sopc_helper_config.config;
}

bool SOPC_CommonHelper_GetInitialized(void)
{
    return SOPC_Atomic_Int_Get(&sopc_helper_config.initialized);
}

void SOPC_Helper_ComEventCb(SOPC_App_Com_Event event, uint32_t IdOrStatus, void* param, uintptr_t helperContext)
{
    if (!SOPC_Atomic_Int_Get(&sopc_helper_config.initialized))
    {
        return;
    }

    SOPC_ComEvent_Fct* clientComEventCb = NULL;
    SOPC_ComEvent_Fct* serverComEventCb = NULL;

    SOPC_Mutex_Lock(&sopc_helper_config.callbacksMutex);
    switch (event)
    {
    /* Client events */
    case SE_REVERSE_ENDPOINT_CLOSED:
    case SE_SESSION_ACTIVATION_FAILURE:
    case SE_ACTIVATED_SESSION:
    case SE_SESSION_REACTIVATING:
    case SE_RCV_SESSION_RESPONSE:
    case SE_CLOSED_SESSION:
    case SE_CLOSED_CHANNEL:
    case SE_RCV_DISCOVERY_RESPONSE:
    case SE_SND_REQUEST_FAILED:
        if (NULL != sopc_helper_config.clientComEventCb)
        {
            clientComEventCb = sopc_helper_config.clientComEventCb;
            // Count the call until its end so that SOPC_CommonHelper_SetClientComEvent(NULL) waits for it
            sopc_helper_config.clientComEventCalls++;
        }
        else
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "Error: common wrapper not configured to manage client event %d\n", event);
        }
        break;
    /* Server events */
    case SE_CLOSED_ENDPOINT:
    case SE_LOCAL_SERVICE_RESPONSE:
        if (NULL != sopc_helper_config.serverComEventCb)
        {
            serverComEventCb = sopc_helper_config.serverComEventCb;
        }
        else
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "Error: common wrapper not configured to manage server event %d\n", event);
        }
        break;
    default:
        SOPC_ASSERT(false && "Unexpected event");
    }
    SOPC_Mutex_Unlock(&sopc_helper_config.callbacksMutex);

    if (NULL != clientComEventCb)
    {
        clientComEventCb(event, IdOrStatus, param, helperContext);

        SOPC_Mutex_Lock(&sopc_helper_config.callbacksMutex);
        sopc_helper_config.clientComEventCalls--;
        if (0 == sopc_helper_config.clientComEventCalls)
        {
            SOPC_Condition_SignalAll(&sopc_helper_config.clientComEventCallsCond);
        }
        SOPC_Mutex_Unlock(&sopc_helper_config.callbacksMutex);
    }
    else if (NULL != serverComEventCb)
    {
        serverComEventCb(event, IdOrStatus, param, helperContext);
    }
}

SOPC_ReturnStatus SOPC_CommonHelper_Initialize(const SOPC_Log_Configuration* optLogConfig,
                                               const SOPC_Audit_Configuration* optAuditConfig)
{
    if (SOPC_Atomic_Int_Get(&sopc_helper_config.initialized))
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (NULL != optLogConfig)
    {
        status = SOPC_Common_Initialize(optLogConfig, optAuditConfig);
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_Internal_PropagateThreadConfiguration();
        status = SOPC_Toolkit_Initialize(SOPC_Helper_ComEventCb);
    }

    SOPC_S2OPC_Config_Initialize(&sopc_helper_config.config);

    if (SOPC_STATUS_OK != status)
    {
        SOPC_Toolkit_Clear();
    }
    else
    {
        SOPC_Mutex_Initialization(&sopc_helper_config.callbacksMutex);
        SOPC_Condition_Init(&sopc_helper_config.clientComEventCallsCond);
        sopc_helper_config.clientComEventCalls = 0;
        SOPC_Atomic_Int_Set(&sopc_helper_config.initialized, (int32_t) true);
    }

    return status;
}

void SOPC_CommonHelper_Clear(void)
{
    if (!SOPC_Atomic_Int_Get(&sopc_helper_config.initialized))
    {
        return;
    }
    SOPC_Atomic_Int_Set(&sopc_helper_config.initialized, (int32_t) false);
    memset(&sopc_helper_config.threadsConfig, 0, sizeof(SOPC_Helper_ThreadsConfig));
    SOPC_ToolkitInternal_ClearThreadConfiguration();
    SOPC_SKscheduler_SetThreadProperties(-1, -1);

    SOPC_Mutex_Lock(&sopc_helper_config.callbacksMutex);
    sopc_helper_config.clientComEventCb = NULL;
    sopc_helper_config.serverComEventCb = NULL;
    SOPC_Mutex_Unlock(&sopc_helper_config.callbacksMutex);
    SOPC_S2OPC_Config_Clear(&sopc_helper_config.config);

    SOPC_Toolkit_Clear();
    SOPC_Condition_Clear(&sopc_helper_config.clientComEventCallsCond);
    SOPC_Mutex_Clear(&sopc_helper_config.callbacksMutex);
}

SOPC_Toolkit_Build_Info SOPC_CommonHelper_GetBuildInfo(void)
{
    return SOPC_ToolkitConfig_GetBuildInfo();
}

SOPC_ReturnStatus SOPC_CommonHelper_SetClientComEvent(SOPC_ComEvent_Fct* clientComEvtCb)
{
    if (!SOPC_Atomic_Int_Get(&sopc_helper_config.initialized))
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_Mutex_Lock(&sopc_helper_config.callbacksMutex);
    sopc_helper_config.clientComEventCb = clientComEvtCb;
    // If the handler is reset, wait for the end of the calls in progress so that no call occurs after the return
    while (NULL == clientComEvtCb && sopc_helper_config.clientComEventCalls > 0)
    {
        SOPC_Mutex_UnlockAndWaitCond(&sopc_helper_config.clientComEventCallsCond, &sopc_helper_config.callbacksMutex);
    }
    SOPC_Mutex_Unlock(&sopc_helper_config.callbacksMutex);

    return SOPC_STATUS_OK;
}

SOPC_ReturnStatus SOPC_CommonHelper_SetServerComEvent(SOPC_ComEvent_Fct* serverComEvtCb)
{
    if (!SOPC_Atomic_Int_Get(&sopc_helper_config.initialized))
    {
        return SOPC_STATUS_INVALID_STATE;
    }

    SOPC_Mutex_Lock(&sopc_helper_config.callbacksMutex);
    sopc_helper_config.serverComEventCb = serverComEvtCb;
    SOPC_Mutex_Unlock(&sopc_helper_config.callbacksMutex);

    return SOPC_STATUS_OK;
}

char** SOPC_CommonHelper_Copy_Char_Array(size_t nbElts, const char** src)
{
    // Array length + NULL terminator
    char** sArray = SOPC_Calloc(nbElts + 1, sizeof(char*));
    if (NULL == sArray)
    {
        return NULL;
    }
    bool ok = true;
    for (size_t i = 0; ok && i < nbElts; i++)
    {
        sArray[i] = SOPC_strdup(src[i]);
        ok = (NULL != sArray[i]);
    }
    if (!ok)
    {
        for (size_t i = 0; i < nbElts; i++)
        {
            SOPC_Free(sArray[i]);
        }
        SOPC_Free(sArray);
        sArray = NULL;
    }

    return sArray;
}

const char* SOPC_SecurityPolicyUriToCstring(SOPC_SecurityPolicy_URI secuUri)
{
    switch (secuUri)
    {
    case SOPC_SecurityPolicy_None:
        return SOPC_SecurityPolicy_None_URI;
    case SOPC_SecurityPolicy_Basic256:
        return SOPC_SecurityPolicy_Basic256_URI;
    case SOPC_SecurityPolicy_Basic256Sha256:
        return SOPC_SecurityPolicy_Basic256Sha256_URI;
    case SOPC_SecurityPolicy_Aes128Sha256RsaOaep:
        return SOPC_SecurityPolicy_Aes128Sha256RsaOaep_URI;
    case SOPC_SecurityPolicy_Aes256Sha256RsaPss:
        return SOPC_SecurityPolicy_Aes256Sha256RsaPss_URI;
    default:
        return NULL;
    }
}
