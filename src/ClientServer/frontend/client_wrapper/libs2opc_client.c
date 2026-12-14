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

#include <string.h>

#include "libs2opc_client.h"
#include "libs2opc_client_internal.h"
#include "libs2opc_common_config.h"
#include "libs2opc_response_helper.h"

#include "sopc_assert.h"
#include "sopc_encodeabletype.h"
#include "sopc_enums.h"
#include "sopc_logger.h"
#include "sopc_macros.h"
#include "sopc_mem_alloc.h"
#include "sopc_threads.h"
#include "sopc_toolkit_async_api.h"
#include "sopc_toolkit_config.h"
#include "sopc_toolkit_config_internal.h"
#include "sopc_types.h"

#include "state_machine.h"

#include "opcua_statuscodes.h"

/* Number of targeted publish token */
#ifndef SOPC_DEFAULT_PUBLISH_N_TOKEN
#define SOPC_DEFAULT_PUBLISH_N_TOKEN 3
#endif

// TODO: change SM behavior to avoid sleep mechanism (use condition variable instead)
#define CONNECTION_TIMEOUT_MS_STEP 50
struct SOPC_ClientConnection
{
    SOPC_ClientConnectionEvent_Fct* connCb;

    // Synchronous treatment
    SOPC_Condition syncCond;
    SOPC_Mutex syncConnMutex;
    bool syncConnDisconStarted;
    bool syncConnDisconEventRcvd;

    uint16_t secureConnectionIdx;
    bool isDiscovery;
    SOPC_StaMac_Machine* stateMachine; // only if !isDiscovery

    // Reference on client's subscriptions (used in case of Disconnect call)
    SOPC_SLinkedList* subscriptions; // list of SOPC_ClientHelper_Subscription*
    // Discovery requests sent and not yet taken by the response treatment (list of SOPC_StaMac_ReqCtx*).
    // Accessed under configMutex only: the list owns its entries, released on connection clear.
    SOPC_SLinkedList* discoveryReqCtxList;
    // Next connection in the deferred free list (see SOPC_ClientHelper_Config::deferredFreeConnections)
    SOPC_ClientConnection* nextDeferredFree;
};

/* The request context is used to manage
   synchronous/asynchronous context for a request */
typedef struct
{
    uint16_t secureConnectionIdx;

    bool isAsyncCall; /* If call is async the callback is set */
    SOPC_ServiceAsyncResp_Fct* asyncRespCb;
    uintptr_t userCtx;

    SOPC_Mutex mutex; /* protect this context */
    SOPC_Condition condition;
    bool finished;  /* set when treatment is done */
    bool abandoned; /* set when a synchronous caller returned on wait expiry: the context is freed on completion */

    bool isDiscoveryModeService;                    /* Set if the endpoint service API was used */
    void* responseResultCtx;                        /* Context dedicated to the request type */
    SOPC_StatusCode status;                         /* Service response status */
    SOPC_ServiceResponse_ReqContext* validationCtx; /* Snapshot for post-send response validation */

} SOPC_ClientHelper_ReqCtx;

static SOPC_ClientHelper_ReqCtx* SOPC_ClientHelperInternal_GenReqCtx_CreateSync(uint16_t secureConnectionIdx,
                                                                                void* responseResultCtx,
                                                                                bool isDiscoveryModeService)
{
    SOPC_ASSERT(NULL != responseResultCtx);

    SOPC_ClientHelper_ReqCtx* result = SOPC_Calloc(1, sizeof(*result));
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    if (NULL != result)
    {
        result->secureConnectionIdx = secureConnectionIdx;
        // isAsyncCall => already false
        // asyncRespCb => already NULL
        // userCtx => already NULL
        // finished => already false
        result->status = SOPC_STATUS_NOK;
        result->isDiscoveryModeService = isDiscoveryModeService;
        result->responseResultCtx = responseResultCtx;
        status = SOPC_STATUS_OK;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Mutex_Initialization(&result->mutex);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Condition_Init(&result->condition);
    }
    if (SOPC_STATUS_OK != status)
    {
        SOPC_Condition_Clear(&result->condition);
        SOPC_Mutex_Clear(&result->mutex);
        SOPC_Free(result);
        result = NULL;
    }
    return result;
}

static SOPC_ClientHelper_ReqCtx* SOPC_ClientHelperInternal_GenReqCtx_CreateAsync(uint16_t secureConnectionIdx,
                                                                                 bool isDiscoveryModeService,
                                                                                 SOPC_ServiceAsyncResp_Fct* asyncRespCb,
                                                                                 uintptr_t userContext)
{
    SOPC_ASSERT(NULL != asyncRespCb);

    SOPC_ClientHelper_ReqCtx* result = SOPC_Calloc(1, sizeof(*result));
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    if (NULL != result)
    {
        result->secureConnectionIdx = secureConnectionIdx;
        result->isAsyncCall = true;
        result->asyncRespCb = asyncRespCb;
        result->userCtx = userContext;
        // finished => already false
        result->status = SOPC_STATUS_NOK;
        result->isDiscoveryModeService = isDiscoveryModeService;
        // responseResultCtx => already NULL
        status = SOPC_STATUS_OK;
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_Mutex_Initialization(&result->mutex);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Condition_Init(&result->condition);
    }
    if (SOPC_STATUS_OK != status)
    {
        SOPC_Condition_Clear(&result->condition);
        SOPC_Mutex_Clear(&result->mutex);
        SOPC_Free(result);
        result = NULL;
    }
    return result;
}

// Create a request context for unicity which will not be used for synchronizing response by client helper
// (for temporary subscription specific behavior which is partially managed by SM)
static SOPC_ClientHelper_ReqCtx* SOPC_ClientHelperInternal_GenReqCtx_CreateNoSync(uint16_t secureConnectionIdx,
                                                                                  uintptr_t userContext)
{
    SOPC_ClientHelper_ReqCtx* result = SOPC_Calloc(1, sizeof(*result));
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    if (NULL != result)
    {
        result->secureConnectionIdx = secureConnectionIdx;
        // isAsyncCall => already false
        // asyncRespCb => already NULL
        result->userCtx = userContext;
        // finished => already false
        // status => already SOPC_STATUS_OK
        // isDiscoveryModeService => already false
        // responseResultCtx => already NULL
        status = SOPC_STATUS_OK;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Mutex_Initialization(&result->mutex);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Condition_Init(&result->condition);
    }
    if (SOPC_STATUS_OK != status)
    {
        SOPC_Condition_Clear(&result->condition);
        SOPC_Mutex_Clear(&result->mutex);
        SOPC_Free(result);
        result = NULL;
    }
    return result;
}

static void SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(SOPC_ClientHelper_ReqCtx* genReqCtx)
{
    SOPC_ASSERT(NULL != genReqCtx);
    SOPC_Condition_Clear(&genReqCtx->condition);
    SOPC_Mutex_Clear(&genReqCtx->mutex);
    SOPC_ServiceResponse_DeleteRequestContext(&genReqCtx->validationCtx);
    /* Avoid "warning: potential null pointer dereference [-Werror=null-dereference]"
     * genReqCtx is not NULL, this is checked by SOPC_ASSERT at the start of this function*/
    SOPC_GCC_DIAGNOSTIC_IGNORE_POTENTIAL_NULL_POINTER_DEREF
    genReqCtx->responseResultCtx = NULL; // shall be freed by caller or previously
    SOPC_GCC_DIAGNOSTIC_RESTORE
    SOPC_Free(genReqCtx);
}

// Wait for condition signaled and finished flag set (context mutex locked by caller)
// When returns OK, operationStatus is set to the global service response status.
// On wait expiry, the context is marked as abandoned: it shall not be freed by the caller since the request
// completion (response treatment or connection clear) may still access it and then frees it.
static SOPC_ReturnStatus SOPC_ClientHelperInternal_GenReqCtx_WaitFinishedOrTimeout(SOPC_ClientHelper_ReqCtx* genReqCtx)
{
    SOPC_ASSERT(NULL != genReqCtx);
    SOPC_ReturnStatus mutStatus = SOPC_STATUS_OK;
    /* Wait for the response */
    while (SOPC_STATUS_OK == mutStatus && !genReqCtx->finished)
    {
        // Note: limit to 2*SOPC_REQUEST_TIMEOUT_MS since a request timeout is at least expected after
        // SOPC_REQUEST_TIMEOUT_MS. It guarantees we will not
        mutStatus =
            SOPC_Mutex_UnlockAndTimedWaitCond(&genReqCtx->condition, &genReqCtx->mutex, 2 * SOPC_REQUEST_TIMEOUT_MS);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus || SOPC_STATUS_TIMEOUT == mutStatus);
    }
    if (!genReqCtx->finished)
    {
        // The caller response variable is no longer valid once the caller returned
        genReqCtx->abandoned = true;
        genReqCtx->responseResultCtx = NULL;
        return SOPC_STATUS_TIMEOUT;
    }
    return genReqCtx->status;
}

static bool SOPC_ClientHelperInternal_CheckConnectionValid(const SOPC_S2OPC_Config* config,
                                                           const SOPC_SecureConnection_Config* secConnConfig)
{
    if (config->clientConfig.secureConnections[secConnConfig->secureConnectionIdx] != secConnConfig)
    {
        return false;
    }
    return true;
}

static SOPC_ReturnStatus SOPC_ClientHelperInternal_MayFinalizeSecureConnection(
    SOPC_S2OPC_Config* config,
    SOPC_SecureConnection_Config* secConnConfig)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    // If configuration is not finalized yet, do it now
    if (!secConnConfig->finalized)
    {
        SOPC_Client_Config* cConfig = &config->clientConfig;
        status = SOPC_ClientConfigHelper_Finalize_SecureConnectionConfig(cConfig, secConnConfig);
    }
    return status;
}

static void SOPC_ClientInternal_EventCbk(uint32_t c_id,
                                         SOPC_StaMac_ApplicativeEvent event,
                                         SOPC_StatusCode status, /* Note: actually a ReturnStatus */
                                         const void* response,
                                         uintptr_t genContext)
{
    SOPC_UNUSED_ARG(c_id); // managed by caller

    // Set when the context is no longer used by the request caller and shall be freed here
    bool freeContext = false;
    SOPC_ClientHelper_ReqCtx* genCtx = (SOPC_ClientHelper_ReqCtx*) genContext;
    SOPC_ReturnStatus statusMutex = SOPC_Mutex_Lock(&genCtx->mutex);
    SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

    if (genCtx->abandoned)
    {
        // Synchronous caller returned on wait expiry: the response is not moved and thus freed by the toolkit
        freeContext = true;
    }
    else if (genCtx->isAsyncCall)
    {
        freeContext = true;
        SOPC_EncodeableType* pEncType = NULL;
        if (SOPC_StaMac_ApplicativeEvent_Response == event)
        {
            pEncType = *(SOPC_EncodeableType* const*) response;
        }
        genCtx->asyncRespCb(pEncType, response, genCtx->userCtx);
    }
    else
    {
        void* responseContext = genCtx->responseResultCtx;
        SOPC_ASSERT(NULL != responseContext);
        if (SOPC_StaMac_ApplicativeEvent_Response == event)
        {
            SOPC_EncodeableType* pEncType = *(SOPC_EncodeableType* const*) response;

            void** genResponseContext = (void**) responseContext;

            status = SOPC_EncodeableObject_Create(pEncType, genResponseContext);
            if (SOPC_STATUS_OK == status)
            {
                SOPC_ASSERT(NULL != *genResponseContext);
                // Move response to application context
                *genResponseContext = memcpy(*genResponseContext, response, pEncType->AllocationSize);
                // Avoid dealloc by caller by resetting content of provided response
                SOPC_GCC_DIAGNOSTIC_IGNORE_CAST_CONST
                SOPC_EncodeableObject_Initialize(pEncType, (void*) response);
                SOPC_GCC_DIAGNOSTIC_RESTORE
            }
            else
            {
                SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "SOPC_ClientInternal_EventCbk: unexpected error for %s creation",
                                       pEncType->TypeName);
            }
        } // else: response is NULL and status is not OK
    }
    genCtx->status = status;

    genCtx->finished = true;
    if (!freeContext)
    {
        /* Signal that the response is available: signal before unlocking since the waiting caller frees the
         * context as soon as it can lock the mutex */
        statusMutex = SOPC_Condition_SignalAll(&genCtx->condition);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);
    }
    statusMutex = SOPC_Mutex_Unlock(&genCtx->mutex);
    SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

    if (freeContext)
    {
        // Context is not necessary anymore
        SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(genCtx);
    }
}

static void SOPC_ClientHelperInternal_NotifySyncConnWaiters(SOPC_ClientConnection* cc)
{
    if (NULL == cc)
    {
        return;
    }

    SOPC_ReturnStatus statusMutex = SOPC_Mutex_Lock(&cc->syncConnMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

    if (cc->syncConnDisconStarted)
    {
        cc->syncConnDisconEventRcvd = true;
        statusMutex = SOPC_Condition_SignalAll(&cc->syncCond);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);
    }

    statusMutex = SOPC_Mutex_Unlock(&cc->syncConnMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);
}

static void SOPC_ClientInternal_ConnectionStateCallback(SOPC_App_Com_Event event,
                                                        SOPC_StatusCode status,
                                                        SOPC_ClientConnection* cc)
{
    SOPC_ASSERT(NULL != cc);
    if (SE_CLOSED_CHANNEL == event || SE_ACTIVATED_SESSION == event)
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        bool unlockedMutex = false;
        // A connection cleared during the event treatment (its free is deferred) is no longer notified
        const bool connectionCleared = (cc != sopc_client_helper_config.secureConnections[cc->secureConnectionIdx]);

        SOPC_ReturnStatus statusMutex = SOPC_Mutex_Lock(&cc->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

        bool isSyncConnDiscon = cc->syncConnDisconStarted;
        if (isSyncConnDiscon)
        {
            cc->syncConnDisconEventRcvd = true;

            /* Synchronous connection operation:
               Signal that the disconnection is done */
            statusMutex = SOPC_Condition_SignalAll(&cc->syncCond);
            SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);
        }

        statusMutex = SOPC_Mutex_Unlock(&cc->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

        if (!isSyncConnDiscon && !connectionCleared)
        {
            /* Unexpected connection event
               or asynchronous connection operation response (NOT IMPLEMENTED YET) */
            SOPC_ClientConnectionEvent connEvent;
            SOPC_StatusCode serviceStatus = status;
            switch (event)
            {
            case SE_ACTIVATED_SESSION:
                connEvent = SOPC_ClientConnectionEvent_Connected;
                break;
            case SE_CLOSED_CHANNEL:
                connEvent = SOPC_ClientConnectionEvent_Disconnected;
                break;
            default:
                SOPC_ASSERT(false);
                return;
            }
            /* Copy the connection data under configMutex because a concurrent Disconnect can clear cc
             * once configMutex is released (the free of cc is deferred to the end of the event treatment) */
            const bool isDiscovery = cc->isDiscovery;
            SOPC_ClientConnectionEvent_Fct* connCb = cc->connCb;
            // Release mutex to avoid possible deadlock in user callback
            mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
            unlockedMutex = true;
            if (!isDiscovery) // inhibit discovery closed channel
            {
                connCb(cc, connEvent, serviceStatus);
            }
        }
        if (!unlockedMutex)
        {
            mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        }
    }
}

void SOPC_ClientInternal_ToolkitEventCallback(SOPC_App_Com_Event event,
                                              uint32_t IdOrStatus,
                                              void* param,
                                              uintptr_t appContext)
{
    SOPC_ClientConnection* cc = NULL;
    SOPC_StaMac_Machine* pSM = NULL;

    if (!SOPC_ClientInternal_IsInitialized())
    {
        return;
    }

    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    bool unlockedMutex = false;
    /* Free the connections (and state machines) cleared during the treatment only at its end,
     * because the treatment (user callbacks included) can still use them after configMutex is released */
    sopc_client_helper_config.eventTreatmentInProgress = true;

    SOPC_StaMac_ReqCtx* staMacCtx = NULL;
    SOPC_ClientHelper_ReqCtx* serviceReqCtx = NULL;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    switch (event)
    {
    /* appCtx is request context */
    case SE_RCV_SESSION_RESPONSE:
    case SE_RCV_DISCOVERY_RESPONSE:
    case SE_SND_REQUEST_FAILED:
        SOPC_ASSERT(0 != appContext);
        // The request context is still allocated because only its event (or the client clear) frees it
        staMacCtx = (SOPC_StaMac_ReqCtx*) appContext;
        if (staMacCtx->isOrphan)
        {
            /* Late event of a request removed from its connection (disconnection or clear).
             * The application context is already completed, so only the request context remains to free.
             * If the append failed, the request context is not in the orphan list. */
            SOPC_UNUSED_RESULT(
                SOPC_SLinkedList_RemoveFromValuePtr(sopc_client_helper_config.orphanReqCtxList, appContext));
            SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ClientInternal_ToolkitEventCallback: event %d of a removed request ignored.",
                                   event);
            SOPC_Free((void*) appContext);
            staMacCtx = NULL;
            status = SOPC_STATUS_INVALID_STATE;
        }
        else
        {
            // Not an orphan, therefore a connection still owns the request context (state machine or discovery list)
            if (SOPC_REQUEST_SCOPE_STATE_MACHINE != staMacCtx->requestScope)
            {
                serviceReqCtx = (SOPC_ClientHelper_ReqCtx*) staMacCtx->appCtx;
                cc = sopc_client_helper_config.secureConnections[serviceReqCtx->secureConnectionIdx];
            }
        }
        break;
    /* appCtx session related event context is connection index */
    case SE_SESSION_ACTIVATION_FAILURE:
    case SE_ACTIVATED_SESSION:
    case SE_SESSION_REACTIVATING:
    case SE_CLOSED_SESSION:
    case SE_CLOSED_CHANNEL:
        cc = sopc_client_helper_config.secureConnections[appContext];
        break;
    /* IdOrStatus is reverse endpoint config index */
    case SE_REVERSE_ENDPOINT_CLOSED:
        SOPC_Logger_TraceInfo(SOPC_LOG_MODULE_CLIENTSERVER, "Reverse endpoint '%s' closed",
                              SOPC_ToolkitClient_GetReverseEndpointURL(IdOrStatus));
        sopc_client_helper_config
            .openedReverseEndpointsFromCfgIdx[SOPC_ClientInternal_GetReverseEPcfgIdxNoOffset(IdOrStatus)] = false;
        mutStatus = SOPC_Condition_SignalAll(&sopc_client_helper_config.reverseEPsClosedCond);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        break;
    default:
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ClientInternal_ToolkitEventCallback: unexpected event %d received.", event);
        status = SOPC_STATUS_NOT_SUPPORTED;
        break;
    }
    if (SOPC_STATUS_OK == status)
    {
        if (NULL != serviceReqCtx && serviceReqCtx->isDiscoveryModeService)
        {
            // Discovery service call (no session) not managed by state machine: direct call to event callback
            SOPC_StaMac_ApplicativeEvent libsubEvent = SOPC_StaMac_ApplicativeEvent_Response;
            if (SE_RCV_DISCOVERY_RESPONSE != event)
            {
                status = SOPC_STATUS_NOK;
                libsubEvent = SOPC_StaMac_ApplicativeEvent_SendFailed;
                // set param to NULL to keep same behavior as non discovery service failure
                param = NULL;
            }
            // Take ownership of the request contexts under configMutex: a connection clear can no longer free them
            uintptr_t removedContext = 0;
            if (NULL != cc)
            {
                removedContext = SOPC_SLinkedList_RemoveFromValuePtr(cc->discoveryReqCtxList, appContext);
            }
            // Release mutex to avoid possible deadlock in user callback
            mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
            unlockedMutex = true;
            if (appContext == removedContext)
            {
                SOPC_ClientInternal_EventCbk(serviceReqCtx->secureConnectionIdx, libsubEvent, status, param,
                                             (uintptr_t) serviceReqCtx);
                SOPC_Free((void*) appContext);
            }
            else
            {
                SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "ClientInternal_ToolkitEventCallback: unknown discovery request context for "
                                       "event %d, ignored.",
                                       event);
            }
        }
        else if (event !=
                 SE_REVERSE_ENDPOINT_CLOSED) // state machine does not manage reverse EPs (excluded from treatment)
        {
            if (NULL != staMacCtx)
            {
                // Service request management provides state machine
                pSM = staMacCtx->pSM;
            }
            else if (NULL != cc)
            {
                // Connection management event: retrieve state machine from connection context
                pSM = sopc_client_helper_config.secureConnections[cc->secureConnectionIdx]->stateMachine;
            }
            if (NULL != pSM)
            {
                // Release mutex to avoid possible deadlock in user callback
                mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
                unlockedMutex = true;
                // Call state machine callback for event treatment
                if (SOPC_StaMac_EventDispatcher(pSM, NULL, event, IdOrStatus, param, appContext) && NULL != cc)
                {
                    // Post process the event in case of connection management events.
                    // Note: this can wake Connect/Disconnect, which can then clear the connection (deferred free).
                    SOPC_ClientInternal_ConnectionStateCallback(event, SOPC_StaMac_GetConnectionStatus(pSM), cc);
                }
                else if (NULL != cc && SOPC_StaMac_IsError(pSM))
                {
                    /* EventDispatcher returned false: ConnectionStateCallback did not run for this event.
                     * Wake synchronous Connect/Disconnect waiters on late or unexpected error transitions.
                     */
                    SOPC_ClientHelperInternal_NotifySyncConnWaiters(cc);
                }
            }
            else
            {
                SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "ClientInternal_ToolkitEventCallback: unexpected context received for event %d.",
                                       event);
            }
        }
    }

    if (unlockedMutex)
    {
        mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }
    sopc_client_helper_config.eventTreatmentInProgress = false;
    SOPC_ClientInternal_FreeDeferredConnections();
    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
}

static SOPC_ReturnStatus SOPC_ClientHelperInternal_CreateClientConnection(
    const SOPC_SecureConnection_Config* secConnConfig,
    bool isDiscovery,
    SOPC_ClientConnection** outClientConnection)
{
    SOPC_ASSERT(secConnConfig != NULL);
    SOPC_ASSERT(outClientConnection != NULL);

    SOPC_ClientConnection* res = SOPC_Calloc(1, sizeof(*res));
    SOPC_StaMac_Machine* stateMachine = NULL;

    if (NULL == res)
    {
        return SOPC_STATUS_OUT_OF_MEMORY;
    }

    // Note: still create state machine even in discovery since it might be used for non-discovery later
    const char* username = NULL;
    const char* password = NULL;

    const SOPC_SerializedCertificate* pUserCertX509 = NULL;
    const SOPC_SerializedAsymmetricKey* pUserKey = NULL;

    if (secConnConfig->sessionConfig.userTokenType == OpcUa_UserTokenType_UserName)
    {
        username = secConnConfig->sessionConfig.userToken.userName.userName;
        password = secConnConfig->sessionConfig.userToken.userName.userPwd;
    }
    else if (secConnConfig->sessionConfig.userTokenType == OpcUa_UserTokenType_Certificate)
    {
        pUserCertX509 = secConnConfig->sessionConfig.userToken.userX509.certX509;
        pUserKey = secConnConfig->sessionConfig.userToken.userX509.keyX509;
    }

    SOPC_ReturnStatus status = SOPC_StaMac_Create(
        secConnConfig->secureChannelConfigIdx, secConnConfig->reverseEndpointConfigIdx,
        secConnConfig->secureConnectionIdx, secConnConfig->sessionConfig.userPolicyId, username, password,
        pUserCertX509, pUserKey, SOPC_DEFAULT_PUBLISH_N_TOKEN, SOPC_ClientInternal_EventCbk, 0, &stateMachine);

    if (SOPC_STATUS_OK == status)
    {
        // Data for synchronous calls
        SOPC_ReturnStatus mutStatus = SOPC_Condition_Init(&res->syncCond);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        mutStatus = SOPC_Mutex_Initialization(&res->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        res->secureConnectionIdx = secConnConfig->secureConnectionIdx;
        res->isDiscovery = isDiscovery;
        res->stateMachine = stateMachine;
        res->subscriptions = SOPC_SLinkedList_Create(0);
        res->discoveryReqCtxList = SOPC_SLinkedList_Create(0);
        if (NULL == res->subscriptions)
        {
            status = SOPC_STATUS_OUT_OF_MEMORY;
        }
    }

    if (SOPC_STATUS_OK == status)
    {
        *outClientConnection = res;
    }
    else
    {
        SOPC_Free(res);
    }

    return status;
}

/* Releases a discovery request left unanswered in the connection discovery request list on connection clear
 * (called with configMutex locked). A synchronous caller still waits on its context: the context is completed
 * as closed and freed by the caller, unless the caller abandoned it on wait expiry. */
static void SOPC_ClientHelperInternal_ClearDiscoveryReqCtx(uint32_t id, uintptr_t val)
{
    SOPC_UNUSED_ARG(id);
    SOPC_StaMac_ReqCtx* reqCtx = (SOPC_StaMac_ReqCtx*) val;
    SOPC_ASSERT(NULL != reqCtx);
    SOPC_ClientHelper_ReqCtx* genReqCtx = (SOPC_ClientHelper_ReqCtx*) reqCtx->appCtx;
    SOPC_ASSERT(NULL != genReqCtx);
    if (genReqCtx->isAsyncCall)
    {
        SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(genReqCtx);
    }
    else
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&genReqCtx->mutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        const bool abandoned = genReqCtx->abandoned;
        if (!abandoned)
        {
            genReqCtx->status = SOPC_STATUS_CLOSED;
            genReqCtx->finished = true;
            mutStatus = SOPC_Condition_SignalAll(&genReqCtx->condition);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        }
        mutStatus = SOPC_Mutex_Unlock(&genReqCtx->mutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        if (abandoned)
        {
            SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(genReqCtx);
        }
    }
    // Kept because the toolkit references the context until its late response or failure event (configMutex held)
    reqCtx->isOrphan = true;
    if (val != SOPC_SLinkedList_Append(sopc_client_helper_config.orphanReqCtxList, 0, val))
    {
        SOPC_Logger_TraceError(
            SOPC_LOG_MODULE_CLIENTSERVER,
            "ClientHelper: unable to keep a pending discovery request context, only freed by its late event");
    }
}

// Frees a cleared connection. The caller must hold configMutex and no event treatment must be in progress.
static void SOPC_ClientHelperInternal_FreeClientConnection(SOPC_ClientConnection* connection)
{
    if (NULL != connection)
    {
        SOPC_ReturnStatus mutStatus;

        // The pending request contexts become orphans and are kept until their late event (configMutex held)
        SOPC_StaMac_Delete(&connection->stateMachine, sopc_client_helper_config.orphanReqCtxList);
        if (SOPC_INVALID_COND != connection->syncCond)
        {
            mutStatus = SOPC_Condition_Clear(&connection->syncCond);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        }
        if (SOPC_INVALID_MUTEX != connection->syncConnMutex)
        {
            mutStatus = SOPC_Mutex_Clear(&connection->syncConnMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
        }
        if (NULL != connection->subscriptions)
        {
            SOPC_SLinkedList_Delete(connection->subscriptions);
            connection->subscriptions = NULL;
        }
        SOPC_Free(connection);
    }
}

void SOPC_ClientInternal_FreeDeferredConnections(void)
{
    while (NULL != sopc_client_helper_config.deferredFreeConnections)
    {
        SOPC_ClientConnection* connection = sopc_client_helper_config.deferredFreeConnections;
        sopc_client_helper_config.deferredFreeConnections = connection->nextDeferredFree;
        SOPC_ClientHelperInternal_FreeClientConnection(connection);
    }
}

// Removes the connection from the configuration, then frees it now or at the end of the event treatment in progress.
// The caller must hold configMutex.
static void SOPC_ClientHelperInternal_ClearClientConnection(SOPC_ClientConnection* connection)
{
    if (NULL != connection)
    {
        if (NULL != connection->discoveryReqCtxList)
        {
            // Clear discovery requests (synchronous callers are released)
            SOPC_SLinkedList_Apply(connection->discoveryReqCtxList, SOPC_ClientHelperInternal_ClearDiscoveryReqCtx);
            SOPC_SLinkedList_Delete(connection->discoveryReqCtxList);
            connection->discoveryReqCtxList = NULL;
        }
        sopc_client_helper_config.secureConnections[connection->secureConnectionIdx] = NULL;
        if (sopc_client_helper_config.eventTreatmentInProgress)
        {
            connection->nextDeferredFree = sopc_client_helper_config.deferredFreeConnections;
            sopc_client_helper_config.deferredFreeConnections = connection;
        }
        else
        {
            SOPC_ClientHelperInternal_FreeClientConnection(connection);
        }
    }
}

static SOPC_ReturnStatus SOPC_ClientHelperInternal_DiscoveryService(bool isSynchronous,
                                                                    SOPC_SecureConnection_Config* secConnConfig,
                                                                    void* request,
                                                                    void** response,
                                                                    uintptr_t userContext,
                                                                    SOPC_ServiceAsyncResp_Fct* asyncRespCb)
{
    bool requestSentToServices = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_ClientConnection* res = NULL;
    SOPC_ClientHelper_ReqCtx* reqCtx = NULL;
    SOPC_StaMac_ReqCtx* smReqCtx = NULL;
    SOPC_ServiceAsyncResp_Fct* customAsyncRespCb = asyncRespCb;
    if (NULL == customAsyncRespCb)
    {
        customAsyncRespCb = sopc_client_helper_config.asyncRespCb;
    }
    if (NULL == secConnConfig || NULL == request || (isSynchronous && NULL == response))
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }

    SOPC_S2OPC_Config* pConfig = SOPC_CommonHelper_GetConfiguration();
    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        // Check connection is valid and is not already created
        if (!SOPC_ClientHelperInternal_CheckConnectionValid(pConfig, secConnConfig) ||
            (!isSynchronous && NULL == customAsyncRespCb))
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_ClientHelperInternal_MayFinalizeSecureConnection(pConfig, secConnConfig);
        }
        if (SOPC_STATUS_OK == status)
        {
            res = sopc_client_helper_config.secureConnections[secConnConfig->secureConnectionIdx];
        }
        const bool connectionAlreadyExists = (NULL != res);
        if (SOPC_STATUS_OK == status && !connectionAlreadyExists)
        {
            status = SOPC_ClientHelperInternal_CreateClientConnection(secConnConfig, true, &res);
            if (SOPC_STATUS_OK == status)
            {
                sopc_client_helper_config.secureConnections[secConnConfig->secureConnectionIdx] = res;
            }
        }

        /* Call discovery service */
        if (SOPC_STATUS_OK == status)
        {
            /* create a context wrapper (use SOPC_StaMac_ReqCtx for unicity with other responses but SM not called) */

            smReqCtx = SOPC_Calloc(1, sizeof(*smReqCtx));
            if (isSynchronous)
            {
                reqCtx = SOPC_ClientHelperInternal_GenReqCtx_CreateSync(res->secureConnectionIdx, response, true);
            }
            else
            {
                reqCtx = SOPC_ClientHelperInternal_GenReqCtx_CreateAsync(res->secureConnectionIdx, true,
                                                                         customAsyncRespCb, userContext);
            }
            if (NULL == smReqCtx || NULL == reqCtx)
            {
                SOPC_Free(smReqCtx);
                smReqCtx = NULL;
                status = SOPC_STATUS_OUT_OF_MEMORY;
            }
            else
            {
                smReqCtx->appCtx = (uintptr_t) reqCtx;
                smReqCtx->requestScope = SOPC_REQUEST_SCOPE_DISCOVERY;
                smReqCtx->requestType = SOPC_REQUEST_TYPE_GET_ENDPOINTS;
            }
        }

        /* Register then send the request under configMutex: once registered, the contexts are owned by the
         * connection discovery request list until the response treatment or the connection clear removes them */
        if (SOPC_STATUS_OK == status)
        {
            uintptr_t addedCtx = SOPC_SLinkedList_Append(res->discoveryReqCtxList, 0, (uintptr_t) smReqCtx);
            if (addedCtx != (uintptr_t) smReqCtx)
            {
                status = SOPC_STATUS_OUT_OF_MEMORY;
            }
            else
            {
                SOPC_EndpointConnectionCfg endpointConnectionCfg = {
                    .reverseEndpointConfigIdx = secConnConfig->reverseEndpointConfigIdx,
                    .secureChannelConfigIdx = secConnConfig->secureChannelConfigIdx};

                status =
                    SOPC_ToolkitClient_AsyncSendDiscoveryRequest(endpointConnectionCfg, request, (uintptr_t) smReqCtx);
                if (SOPC_STATUS_OK == status)
                {
                    requestSentToServices = true;
                }
                else
                {
                    addedCtx = SOPC_SLinkedList_RemoveFromValuePtr(res->discoveryReqCtxList, (uintptr_t) smReqCtx);
                    SOPC_ASSERT(addedCtx == (uintptr_t) smReqCtx);
                }
            }
        }

        if (SOPC_STATUS_OK != status)
        {
            // Request not sent: contexts still owned by this function
            SOPC_Free(smReqCtx);
            if (NULL != reqCtx)
            {
                SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(reqCtx);
            }
        }

        if (SOPC_STATUS_OK != status && !connectionAlreadyExists)
        {
            // Clean created connection only if it was created in this function call
            SOPC_ClientHelperInternal_ClearClientConnection(res);
        }
        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    /* Wait for the result if sync operation: the context is completed either by the response treatment or by the
     * connection clear, then freed here */
    if (isSynchronous && SOPC_STATUS_OK == status)
    {
        SOPC_ReturnStatus statusMutex = SOPC_Mutex_Lock(&reqCtx->mutex);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

        /* Wait for the response => status OK (response received) */
        status = SOPC_ClientHelperInternal_GenReqCtx_WaitFinishedOrTimeout(reqCtx);

        // Abandoned context (wait expiry) is freed on request completion
        const bool reqCtxAbandoned = reqCtx->abandoned;
        statusMutex = SOPC_Mutex_Unlock(&reqCtx->mutex);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

        if (!reqCtxAbandoned)
        {
            SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(reqCtx);
        }
    }
    if (!requestSentToServices && NULL != request)
    {
        SOPC_EncodeableObject_Delete(*(SOPC_EncodeableType**) request, &request);
    }

    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_DiscoveryServiceAsync(SOPC_SecureConnection_Config* secConnConfig,
                                                          void* request,
                                                          uintptr_t userContext)
{
    return SOPC_ClientHelperInternal_DiscoveryService(false, secConnConfig, request, NULL, userContext, NULL);
}

SOPC_ReturnStatus SOPC_ClientHelper_DiscoveryServiceAsyncCustom(SOPC_SecureConnection_Config* secConnConfig,
                                                                void* request,
                                                                uintptr_t userContext,
                                                                SOPC_ServiceAsyncResp_Fct* asyncRespCb)
{
    return SOPC_ClientHelperInternal_DiscoveryService(false, secConnConfig, request, NULL, userContext, asyncRespCb);
}

SOPC_ReturnStatus SOPC_ClientHelper_DiscoveryServiceSync(SOPC_SecureConnection_Config* secConnConfig,
                                                         void* request,
                                                         void** response)
{
    SOPC_ReturnStatus status =
        SOPC_ClientHelperInternal_DiscoveryService(true, secConnConfig, request, response, 0, NULL);
    SOPC_ReturnStatus discoStatus = SOPC_ClientHelper_DiscoveryAsyncCloseConnection(secConnConfig);
    if (SOPC_STATUS_OK == status && SOPC_STATUS_OK != discoStatus)
    {
        status = discoStatus;
    }
    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_Connect(SOPC_SecureConnection_Config* secConnConfig,
                                            SOPC_ClientConnectionEvent_Fct* connectEventCb,
                                            SOPC_ClientConnection** secureConnection)
{
    if (NULL == secConnConfig || NULL == connectEventCb || NULL == secureConnection)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }

    SOPC_S2OPC_Config* pConfig = SOPC_CommonHelper_GetConfiguration();
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    // Check connection is valid and is not already created
    SOPC_ClientConnection* res = sopc_client_helper_config.secureConnections[secConnConfig->secureConnectionIdx];
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (!SOPC_ClientHelperInternal_CheckConnectionValid(pConfig, secConnConfig))
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ClientHelperInternal_MayFinalizeSecureConnection(pConfig, secConnConfig);
    }

    const bool connectionAlreadyExists = (NULL != res);

    if (SOPC_STATUS_OK == status && NULL != res)
    {
        if (res->isDiscovery)
        {
            // The only case authorized for an existing connection is a discovery connection which is also valid for
            // non-discovery (<=> !secConnConfig->isDiscoveryConnection)
            res->isDiscovery = false;
        }
        else
        {
            // Connect already called, do not allow a new connect call
            status = SOPC_STATUS_INVALID_STATE;
        }
    }

    if (SOPC_STATUS_OK == status && !connectionAlreadyExists)
    {
        status = SOPC_ClientHelperInternal_CreateClientConnection(secConnConfig, false, &res);
        if (SOPC_STATUS_OK == status)
        {
            sopc_client_helper_config.secureConnections[secConnConfig->secureConnectionIdx] = res;
        }
    }

    if (SOPC_STATUS_OK == status)
    {
        res->connCb = connectEventCb;
    }

    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    /* Starts the machine */
    if (SOPC_STATUS_OK == status)
    {
        mutStatus = SOPC_Mutex_Lock(&res->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (!res->syncConnDisconStarted)
        {
            // Start connection events inhibition for the user application callback
            res->syncConnDisconStarted = true;
            status = SOPC_StaMac_StartSession(res->stateMachine);
        }
        else
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        if (SOPC_STATUS_OK == status)
        {
            bool connectedOrError = false;
            // note: we wait until connected or on error (or TIMEOUT) after waiting  at least 1 loop to be run
            // (syncConnDisconEventRcvd condition set)
            while (SOPC_STATUS_OK == status && !connectedOrError)
            {
                // Reset received event flag as it was not the one expected (we are still NOT in connected state or
                // error)
                res->syncConnDisconEventRcvd = false;
                // Note: we ensure the timeout occurs in degraded case where the condition is not signaled
                // (e.g. concurrent calls to SOPC_StaMac_StartSession / SOPC_StaMac_StopSession /
                //  SOPC_StaMac_StopsWithError)
                status =
                    SOPC_Mutex_UnlockAndTimedWaitCond(&res->syncCond, &res->syncConnMutex, 2 * SOPC_REQUEST_TIMEOUT_MS);
                // Guarantee we wait at least one of those 2 cases: event trigged or timeout
                if (res->syncConnDisconEventRcvd || SOPC_STATUS_TIMEOUT == status)
                {
                    // Check condition for stop, note that if status is TIMEOUT it will stop the loop anyway (!= OK)
                    connectedOrError =
                        SOPC_StaMac_IsError(res->stateMachine) || SOPC_StaMac_IsConnected(res->stateMachine);
                    status = connectedOrError ? SOPC_STATUS_OK : status; // keep timeout only if !connectedOrError
                }
            }

            if (SOPC_StaMac_IsError(res->stateMachine) || !SOPC_StaMac_IsConnected(res->stateMachine))
            {
                status = SOPC_STATUS_CLOSED;
            }
        }

        // End connection events inhibition for the user application callback + reset event received flag
        res->syncConnDisconStarted = false;
        res->syncConnDisconEventRcvd = false;

        mutStatus = SOPC_Mutex_Unlock(&res->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    if (SOPC_STATUS_OK == status)
    {
        *secureConnection = res;
    }
    else if (!connectionAlreadyExists)
    {
        // Only clear connection if it was created in this function call.
        // Clear under configMutex (as on disconnection): serialized with the connection events treatment.
        mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        SOPC_ClientHelperInternal_ClearClientConnection(res);

        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    return status;
}

static SOPC_ReturnStatus SOPC_ClientHelperInternal_Disconnect(SOPC_ClientConnection** secureConnection,
                                                              bool isDiscovery)
{
    if (NULL == secureConnection || NULL == *secureConnection)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    SOPC_ClientConnection* pSc = *secureConnection;

    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    SOPC_ReturnStatus status = SOPC_STATUS_INVALID_STATE;
    SOPC_StaMac_Machine* pSM = NULL;

    SOPC_SLinkedList* subscriptions = NULL;

    if (pSc == sopc_client_helper_config.secureConnections[pSc->secureConnectionIdx])
    {
        status = SOPC_STATUS_OK;
        pSM = pSc->stateMachine;
        subscriptions = pSc->subscriptions;
    } // else: SOPC_STATUS_INVALID_STATE;

    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    // Early return after mutex unlock
    if (SOPC_STATUS_OK != status)
    {
        return status;
    }

    // Delete the subscriptions if there is still at least one created
    if (subscriptions != NULL)
    {
        // Store the subs in an array
        uint32_t nbrOfSubs = SOPC_SLinkedList_GetLength(subscriptions);
        uint32_t nbrOfSubsIndex = 0;
        SOPC_ClientHelper_Subscription** subsToDelete = SOPC_Calloc(nbrOfSubs, sizeof(SOPC_ClientHelper_Subscription*));
        SOPC_SLinkedListIterator it = SOPC_SLinkedList_GetIterator(subscriptions);
        SOPC_ClientHelper_Subscription* sub = (SOPC_ClientHelper_Subscription*) SOPC_SLinkedList_Next(&it);
        while (NULL != sub)
        {
            SOPC_ASSERT(nbrOfSubsIndex < nbrOfSubs);
            subsToDelete[nbrOfSubsIndex] = sub;
            nbrOfSubsIndex++;
            sub = (SOPC_ClientHelper_Subscription*) SOPC_SLinkedList_Next(&it);
        }

        // Delete them
        for (uint32_t i = 0; i < nbrOfSubs; i++)
        {
            SOPC_ReturnStatus localStatus = SOPC_ClientHelper_DeleteSubscription(&subsToDelete[i]);
            SOPC_UNUSED_RESULT(localStatus); // We still want to disconnect the client connection anyway
        }
        SOPC_Free(subsToDelete);
    }

    // Note: in discovery mode, SM is unused for messages but we use it for closing channel
    if (SOPC_StaMac_IsConnected(pSM) || isDiscovery)
    {
        mutStatus = SOPC_Mutex_Lock(&pSc->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (!pSc->syncConnDisconStarted)
        {
            pSc->syncConnDisconStarted = true;
            if (!isDiscovery)
            {
                status = SOPC_StaMac_StopSession(pSM);
            }
            else
            {
                SOPC_StaMac_CloseChannel(pSM);
            }
        }
        else
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        bool disconnectedOrError = false;
        // note: we wait until disconnected or on error (or TIMEOUT) after waiting  at least 1 loop to be run
        // (syncConnDisconEventRcvd condition set)
        while (SOPC_STATUS_OK == status && !disconnectedOrError)
        {
            // Reset received event flag as it was not the one expected
            // (we are still NOT in disconnected state or error)
            pSc->syncConnDisconEventRcvd = false;
            // Note: we ensure the timeout occurs in degraded case where the condition is not signaled
            // (e.g. concurrent calls to SOPC_StaMac_StartSession / SOPC_StaMac_StopSession /
            //  SOPC_StaMac_StopsWithError)
            status =
                SOPC_Mutex_UnlockAndTimedWaitCond(&pSc->syncCond, &pSc->syncConnMutex, 2 * SOPC_REQUEST_TIMEOUT_MS);
            // Guarantee we wait at least one of those 2 cases: event trigged or timeout
            if (pSc->syncConnDisconEventRcvd || SOPC_STATUS_TIMEOUT == status)
            {
                // Check condition for stop, note that if status is TIMEOUT it will stop the loop anyway (!= OK)
                disconnectedOrError =
                    SOPC_StaMac_IsError(pSc->stateMachine) || !SOPC_StaMac_IsConnected(pSc->stateMachine);
                status = disconnectedOrError ? SOPC_STATUS_OK : status; // keep timeout only if !disconnectedOrError
            }
        }

        // End connection events inhibition for the user application callback + reset event received flag
        pSc->syncConnDisconStarted = false;
        pSc->syncConnDisconEventRcvd = false;

        mutStatus = SOPC_Mutex_Unlock(&pSc->syncConnMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    if (SOPC_STATUS_OK == status)
    {
        // Application requests still pending: taken back from the state machine before its deletion
        SOPC_SLinkedList* pendingAppReqCtxList = SOPC_SLinkedList_Create(0);
        const uint16_t secureConnectionIdx = pSc->secureConnectionIdx;

        mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (NULL != pendingAppReqCtxList && NULL != pSc->stateMachine &&
            SOPC_STATUS_OK != SOPC_StaMac_PopApplicativeRequests(pSc->stateMachine, pendingAppReqCtxList,
                                                                 sopc_client_helper_config.orphanReqCtxList))
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "Disconnect: unable to complete all pending requests of connection %" PRIu16,
                                   secureConnectionIdx);
        }

        SOPC_ClientHelperInternal_ClearClientConnection(pSc);

        *secureConnection = NULL;

        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        // Complete pending requests as closed outside configMutex since the asynchronous response callback is called
        if (NULL != pendingAppReqCtxList)
        {
            uintptr_t genCtx = SOPC_SLinkedList_PopHead(pendingAppReqCtxList);
            while (0 != genCtx)
            {
                SOPC_ClientInternal_EventCbk(secureConnectionIdx, SOPC_StaMac_ApplicativeEvent_SendFailed,
                                             (SOPC_StatusCode) SOPC_STATUS_CLOSED, NULL, genCtx);
                genCtx = SOPC_SLinkedList_PopHead(pendingAppReqCtxList);
            }
            SOPC_SLinkedList_Delete(pendingAppReqCtxList);
        }
    }

    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_Disconnect(SOPC_ClientConnection** secureConnection)
{
    return SOPC_ClientHelperInternal_Disconnect(secureConnection, false);
}

SOPC_ReturnStatus SOPC_ClientHelper_DiscoveryAsyncCloseConnection(SOPC_SecureConnection_Config* secConnConfig)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_ClientConnection* res = NULL;
    if (NULL == secConnConfig)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }

    SOPC_S2OPC_Config* pConfig = SOPC_CommonHelper_GetConfiguration();
    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        // Check connection is valid and is not already created
        if (!SOPC_ClientHelperInternal_CheckConnectionValid(pConfig, secConnConfig))
        {
            status = SOPC_STATUS_INVALID_STATE;
        }
        if (SOPC_STATUS_OK == status)
        {
            res = sopc_client_helper_config.secureConnections[secConnConfig->secureConnectionIdx];
            if (NULL == res)
            {
                status = SOPC_STATUS_INVALID_STATE;
            }
            else if (!res->isDiscovery)
            {
                status = SOPC_STATUS_WOULD_BLOCK;
            }
        }
        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_ClientHelperInternal_Disconnect(&res, true);
        }
    }
    return status;
}

// Used to filter requests in generic services functions:
// for now forbids acting on the SM subscription managed internally
static SOPC_ReturnStatus SOPC_ClientHelperInternal_FilterService(SOPC_ClientConnection* secureConnection, void* request)
{
    SOPC_EncodeableType* encType = *(SOPC_EncodeableType**) request;
    if (&OpcUa_ModifySubscriptionRequest_EncodeableType == encType)
    {
        if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                          ((OpcUa_ModifySubscriptionRequest*) request)->SubscriptionId))
        {
            return SOPC_STATUS_INVALID_PARAMETERS;
        }
    }
    else if (&OpcUa_SetPublishingModeRequest_EncodeableType == encType)
    {
        for (int32_t i = 0; i < ((OpcUa_SetPublishingModeRequest*) request)->NoOfSubscriptionIds; i++)
        {
            if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                              ((OpcUa_SetPublishingModeRequest*) request)->SubscriptionIds[i]))
            {
                return SOPC_STATUS_INVALID_PARAMETERS;
            }
        }
    } // Note: Publish and Republish are not associated to the subscription but the session
      // => do not filter (app responsibilty not to use it)
    else if (&OpcUa_TransferSubscriptionsRequest_EncodeableType == encType)
    {
        for (int32_t i = 0; i < ((OpcUa_TransferSubscriptionsRequest*) request)->NoOfSubscriptionIds; i++)
        {
            if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                              ((OpcUa_TransferSubscriptionsRequest*) request)->SubscriptionIds[i]))
            {
                return SOPC_STATUS_INVALID_PARAMETERS;
            }
        }
    }
    else if (&OpcUa_DeleteSubscriptionsRequest_EncodeableType == encType)
    {
        for (int32_t i = 0; i < ((OpcUa_DeleteSubscriptionsRequest*) request)->NoOfSubscriptionIds; i++)
        {
            if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                              ((OpcUa_DeleteSubscriptionsRequest*) request)->SubscriptionIds[i]))
            {
                return SOPC_STATUS_INVALID_PARAMETERS;
            }
        }
    }
    else if (&OpcUa_CreateMonitoredItemsRequest_EncodeableType == encType)
    {
        if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                          ((OpcUa_CreateMonitoredItemsRequest*) request)->SubscriptionId))
        {
            return SOPC_STATUS_INVALID_PARAMETERS;
        }
    }
    else if (&OpcUa_ModifyMonitoredItemsRequest_EncodeableType == encType)
    {
        if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                          ((OpcUa_ModifyMonitoredItemsRequest*) request)->SubscriptionId))
        {
            return SOPC_STATUS_INVALID_PARAMETERS;
        }
    }
    else if (&OpcUa_SetMonitoringModeRequest_EncodeableType == encType)
    {
        if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                          ((OpcUa_SetMonitoringModeRequest*) request)->SubscriptionId))
        {
            return SOPC_STATUS_INVALID_PARAMETERS;
        }
    }
    else if (&OpcUa_SetTriggeringRequest_EncodeableType == encType)
    {
        if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                          ((OpcUa_SetTriggeringRequest*) request)->SubscriptionId))
        {
            return SOPC_STATUS_INVALID_PARAMETERS;
        }
    }
    else if (&OpcUa_DeleteMonitoredItemsRequest_EncodeableType == encType)
    {
        if (SOPC_StaMac_HasSubscriptionId(secureConnection->stateMachine,
                                          ((OpcUa_DeleteMonitoredItemsRequest*) request)->SubscriptionId))
        {
            return SOPC_STATUS_INVALID_PARAMETERS;
        }
    }
    return SOPC_STATUS_OK;
}

static SOPC_ReturnStatus SOPC_ClientHelperInternal_Service(bool isSynchronous,
                                                           SOPC_ClientConnection* secureConnection,
                                                           void* request,
                                                           void** response,
                                                           uintptr_t userContext,
                                                           SOPC_ServiceAsyncResp_Fct* asyncRespCb,
                                                           bool filterService)
{
    SOPC_StaMac_Machine* pSM = NULL;
    SOPC_ClientHelper_ReqCtx* reqCtx = NULL;

    bool requestSentToServices = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_ServiceAsyncResp_Fct* customAsyncRespCb = asyncRespCb;
    if (NULL == customAsyncRespCb)
    {
        customAsyncRespCb = sopc_client_helper_config.asyncRespCb;
    }
    if (NULL == secureConnection || NULL == request)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }

    if (isSynchronous && (NULL == response || NULL != asyncRespCb))
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }

    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    if (SOPC_STATUS_OK == status)
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (filterService)
        {
            status = SOPC_ClientHelperInternal_FilterService(secureConnection, request);
        }

        if (secureConnection != sopc_client_helper_config.secureConnections[secureConnection->secureConnectionIdx] ||
            (!isSynchronous && NULL == customAsyncRespCb))
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        /* Call service */
        if (SOPC_STATUS_OK == status)
        {
            pSM = secureConnection->stateMachine;
            /* create a request context */
            if (isSynchronous)
            {
                reqCtx = SOPC_ClientHelperInternal_GenReqCtx_CreateSync(secureConnection->secureConnectionIdx, response,
                                                                        false);
            }
            else
            {
                reqCtx = SOPC_ClientHelperInternal_GenReqCtx_CreateAsync(secureConnection->secureConnectionIdx, false,
                                                                         customAsyncRespCb, userContext);
            }
            if (NULL == reqCtx)
            {
                status = SOPC_STATUS_OUT_OF_MEMORY;
            }
        }

        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    /* send the request and wait for the result if sync operation */
    if (SOPC_STATUS_OK == status)
    {
        /* Prepare the synchronous context */
        SOPC_ReturnStatus statusMutex = SOPC_Mutex_Lock(&reqCtx->mutex);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

        if (SOPC_STATUS_OK == status)
        {
            reqCtx->validationCtx = SOPC_ServiceResponse_CreateRequestContext(request);
            /* NULL: unsupported service type or OOM — validation skipped. */
        }

        /* send the request */

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_StaMac_SendRequest(pSM, request, (uintptr_t) reqCtx, SOPC_REQUEST_SCOPE_APPLICATION,
                                             SOPC_REQUEST_TYPE_USER);
            requestSentToServices = (SOPC_STATUS_OK == status);
        }

        if (isSynchronous && SOPC_STATUS_OK == status)
        {
            /* Wait for the response => status OK (response received) */
            status = SOPC_ClientHelperInternal_GenReqCtx_WaitFinishedOrTimeout(reqCtx);

            if (SOPC_STATUS_OK == status)
            {
                status = reqCtx->status;
            }
            if (SOPC_STATUS_OK == status && NULL != reqCtx->validationCtx && NULL != response)
            {
                status = SOPC_ServiceResponse_ValidateResultCount(&reqCtx->validationCtx, *response);
                if (SOPC_STATUS_NOK == status)
                {
                    // Result count is unexpected => delete the response
                    SOPC_EncodeableType* pEncType = *(SOPC_EncodeableType**) *response;
                    SOPC_EncodeableObject_Delete(pEncType, response);
                }
                else
                {
                    // Verification cannot be done or does not comply with a request maximum only (e.g. Browse)
                    // => keep the response
                    status = SOPC_STATUS_OK;
                }
            }
        }

        // Abandoned context (wait expiry) is freed on request completion
        const bool reqCtxAbandoned = reqCtx->abandoned;
        statusMutex = SOPC_Mutex_Unlock(&reqCtx->mutex);
        SOPC_ASSERT(SOPC_STATUS_OK == statusMutex);

        if ((SOPC_STATUS_OK != status || isSynchronous) && !reqCtxAbandoned)
        {
            SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(reqCtx);
        }
    }
    if (!requestSentToServices && NULL != request)
    {
        SOPC_EncodeableObject_Delete(*(SOPC_EncodeableType**) request, &request);
    }
    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_ServiceAsync(SOPC_ClientConnection* secureConnection,
                                                 void* request,
                                                 uintptr_t userContext)
{
    return SOPC_ClientHelperInternal_Service(false, secureConnection, request, NULL, userContext, NULL, true);
}

SOPC_ReturnStatus SOPC_ClientHelper_ServiceAsyncCustom(SOPC_ClientConnection* secureConnection,
                                                       void* request,
                                                       uintptr_t userContext,
                                                       SOPC_ServiceAsyncResp_Fct* asyncRespCb)
{
    return SOPC_ClientHelperInternal_Service(false, secureConnection, request, NULL, userContext, asyncRespCb, true);
}

SOPC_ReturnStatus SOPC_ClientHelper_ServiceSync(SOPC_ClientConnection* secureConnection, void* request, void** response)
{
    return SOPC_ClientHelperInternal_Service(true, secureConnection, request, response, 0, NULL, true);
}

struct SOPC_ClientHelper_Subscription
{
    SOPC_ClientConnection* secureConnection;
    uint32_t subscriptionId;
    uintptr_t userParam;

    SOPC_ClientSubscriptionNotification_Fct* subNotifCb;
    /* Context provided to the state machine: it identifies the subscription because the server can reuse the id
     * of a subscription it closed. It is owned by this instance and freed on its deletion. */
    SOPC_ClientHelper_ReqCtx* reqCtx;
};

// Returns true if the subscription still exists in the state machine (not closed by the server).
static bool SOPC_ClientHelperInternal_HasSubscription(const SOPC_ClientHelper_Subscription* subscription)
{
    return SOPC_StaMac_HasSubscription(subscription->secureConnection->stateMachine, subscription->subscriptionId,
                                       (uintptr_t) subscription->reqCtx);
}

static void SOPC_StaMacNotification_Cbk(uintptr_t subscriptionAppCtx,
                                        SOPC_StatusCode status,
                                        SOPC_EncodeableType* notificationType,
                                        uint32_t nbNotifElts,
                                        const void* notification,
                                        uintptr_t* monitoredItemCtxArray)
{
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return;
    }
    if (NULL != (SOPC_ClientHelper_ReqCtx*) subscriptionAppCtx)
    {
        SOPC_ClientHelper_ReqCtx* subCtx = (SOPC_ClientHelper_ReqCtx*) subscriptionAppCtx;
        SOPC_ClientHelper_Subscription* subInst = (SOPC_ClientHelper_Subscription*) subCtx->userCtx;
        if (NULL != subInst && NULL != subInst->subNotifCb)
        {
            subInst->subNotifCb(subInst, status, notificationType, nbNotifElts, notification, monitoredItemCtxArray);
        }
    }
}

SOPC_ClientHelper_Subscription* SOPC_ClientHelper_CreateSubscription(
    SOPC_ClientConnection* secureConnection,
    OpcUa_CreateSubscriptionRequest* subParams,
    SOPC_ClientSubscriptionNotification_Fct* subNotifCb,
    uintptr_t userParam)
{
    bool requestInStaMac = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_ClientHelper_Subscription* subInstance = NULL;

    if (NULL == secureConnection || NULL == subParams || NULL == subNotifCb)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }

    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    if (SOPC_STATUS_OK == status)
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        SOPC_StaMac_Machine* pSM = NULL;

        if (secureConnection != sopc_client_helper_config.secureConnections[secureConnection->secureConnectionIdx])
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        subInstance = SOPC_Calloc(1, sizeof(*subInstance));
        if (NULL == subInstance)
        {
            status = SOPC_STATUS_OUT_OF_MEMORY;
        }
        else
        {
            subInstance->subNotifCb = subNotifCb;
        }
        /* Get SM and configure notification CB if not configured yet */
        if (SOPC_STATUS_OK == status)
        {
            pSM = secureConnection->stateMachine;
            // Define the state machine notif callback only if it has no active sub
            if (!SOPC_StaMac_HasAnySubscription(pSM))
            {
                status = SOPC_StaMac_NewConfigureNotificationCallback(pSM, SOPC_StaMacNotification_Cbk);
            }
        }
        /* Create the unified context for client helper layer */
        SOPC_ClientHelper_ReqCtx* reqCtx = NULL;
        if (SOPC_STATUS_OK == status)
        {
            reqCtx = SOPC_ClientHelperInternal_GenReqCtx_CreateNoSync(secureConnection->secureConnectionIdx,
                                                                      (uintptr_t) subInstance);
            status = (NULL != reqCtx) ? SOPC_STATUS_OK : SOPC_STATUS_OUT_OF_MEMORY;
        }
        /* Create the subscription */
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_StaMac_NewCreateSubscription(pSM, subParams, (uintptr_t) reqCtx);
            requestInStaMac = true;
        }

        /* Release the lock so that the event handler can work properly while waiting */

        /* Wait for the subscription to be created */
        if (SOPC_STATUS_OK == status)
        {
            int count = 0;
            while (!SOPC_StaMac_IsError(pSM) &&
                   SOPC_StaMac_IsSubscriptionInProgress(pSM) && // Wait for the new sub to be created
                   count * CONNECTION_TIMEOUT_MS_STEP < SOPC_REQUEST_TIMEOUT_MS)
            {
                mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
                SOPC_Sleep(CONNECTION_TIMEOUT_MS_STEP);

                mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
                ++count;
            }
            if (SOPC_StaMac_IsSubscriptionInProgressCreated(pSM))
            {
                subInstance->secureConnection = secureConnection;
                subInstance->subscriptionId = SOPC_StaMac_GetLatestSubscriptionId(pSM);
                subInstance->userParam = userParam;
                subInstance->reqCtx = reqCtx;
            }
            else if (count * CONNECTION_TIMEOUT_MS_STEP >= SOPC_REQUEST_TIMEOUT_MS)
            {
                status = SOPC_STATUS_TIMEOUT;
                SOPC_StaMac_StopsWithError(pSM, OpcUa_BadTimeout);
            }
            else
            {
                // Creation of the sub failed: there's no more sub in progress && sub in progress created = false
                // (e.g. ServiceFault received, the connection remains usable)
                status = SOPC_STATUS_NOK;
            }
        }

        if (SOPC_STATUS_OK != status)
        {
            // If state machine has no subscription, reset state machine callback
            if (!SOPC_StaMac_HasAnySubscription(pSM))
            {
                SOPC_UNUSED_RESULT(SOPC_StaMac_NewConfigureNotificationCallback(pSM, NULL));
            }
            SOPC_Free(subInstance);
        }
        else
        {
            // Keep track of the created subscription instance in case it is not deleted on disconnect call
            SOPC_SLinkedList_Append(secureConnection->subscriptions, 0, (uintptr_t) subInstance);
        }

        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        // Free the allocated context if the subscription creation failed, otherwise kept during subscription
        // lifetime
        if (SOPC_STATUS_OK != status && NULL != reqCtx)
        {
            SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(reqCtx);
        }
    }

    // Free the provided request if the subscription creation failed and request not provided to StaMac
    if (!requestInStaMac && NULL != subParams)
    {
        SOPC_EncodeableObject_Delete(subParams->encodeableType, (void**) &subParams);
    }
    if (SOPC_STATUS_OK == status)
    {
        return subInstance;
    }
    else
    {
        return NULL;
    }
}

SOPC_ReturnStatus SOPC_ClientHelper_Subscription_SetAvailableTokens(SOPC_ClientConnection* secureConnection,
                                                                    uint32_t nbPublishTokens)
{
    if (nbPublishTokens == 0 || NULL == secureConnection)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (secureConnection != sopc_client_helper_config.secureConnections[secureConnection->secureConnectionIdx])
    {
        status = SOPC_STATUS_INVALID_STATE;
    }
    else
    {
        SOPC_StaMac_Machine* pSM = secureConnection->stateMachine;
        status = SOPC_StaMac_SetSubscriptionNbTokens(pSM, nbPublishTokens);
    }
    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_Subscription_GetRevisedParameters(SOPC_ClientHelper_Subscription* subscription,
                                                                      double* revisedPublishingInterval,
                                                                      uint32_t* revisedLifetimeCount,
                                                                      uint32_t* revisedMaxKeepAliveCount)
{
    if (NULL == subscription || NULL == subscription->secureConnection)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    SOPC_StaMac_Machine* pSM = subscription->secureConnection->stateMachine;
    SOPC_ReturnStatus status = SOPC_STATUS_INVALID_STATE;
    if (SOPC_ClientHelperInternal_HasSubscription(subscription))
    {
        status = SOPC_StaMac_GetSubscriptionRevisedParams(pSM, subscription->subscriptionId, revisedPublishingInterval,
                                                          revisedLifetimeCount, revisedMaxKeepAliveCount);
    }
    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    return status;
}

uintptr_t SOPC_ClientHelper_Subscription_GetUserParam(const SOPC_ClientHelper_Subscription* subscription)
{
    if (NULL == subscription || NULL == subscription->secureConnection)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    return subscription->userParam;
}

SOPC_ClientConnection* SOPC_ClientHelper_GetSecureConnection(const SOPC_ClientHelper_Subscription* subscription)
{
    if (NULL == subscription || NULL == subscription->secureConnection)
    {
        return NULL;
    }
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return NULL;
    }
    // Check connection is still valid in configuration
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (subscription->secureConnection !=
        sopc_client_helper_config.secureConnections[subscription->secureConnection->secureConnectionIdx])
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    if (SOPC_STATUS_OK != status)
    {
        return NULL;
    }
    return subscription->secureConnection;
}

SOPC_ReturnStatus SOPC_ClientHelper_GetSubscriptionId(const SOPC_ClientHelper_Subscription* subscription,
                                                      uint32_t* pSubscriptionId)
{
    if (NULL == subscription || NULL == pSubscriptionId)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    *pSubscriptionId = subscription->subscriptionId;

    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    return SOPC_STATUS_OK;
}

SOPC_ReturnStatus SOPC_ClientHelper_Subscription_CreateMonitoredItems(
    const SOPC_ClientHelper_Subscription* subscription,
    OpcUa_CreateMonitoredItemsRequest* monitoredItemsReq,
    const uintptr_t* monitoredItemCtxArray,
    OpcUa_CreateMonitoredItemsResponse* monitoredItemsResp)
{
    bool requestInStaMac = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    if (NULL == subscription || NULL == subscription->secureConnection || NULL == monitoredItemsReq)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    if (SOPC_STATUS_OK == status)
    {
        SOPC_CreateMonitoredItems_Ctx* appCtx = NULL;

        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (subscription->secureConnection !=
            sopc_client_helper_config.secureConnections[subscription->secureConnection->secureConnectionIdx])
        {
            status = SOPC_STATUS_INVALID_STATE;
        }
        else if (!SOPC_ClientHelperInternal_HasSubscription(subscription))
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        if (SOPC_STATUS_OK == status)
        {
            appCtx = SOPC_Calloc(1, sizeof(*appCtx));
            if (NULL != appCtx)
            {
                appCtx->Results = monitoredItemsResp;
            }
            else
            {
                status = SOPC_STATUS_OUT_OF_MEMORY;
            }
        }

        SOPC_StaMac_Machine* pSM = subscription->secureConnection->stateMachine;

        /* Create the monitored items and wait for its creation */
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_StaMac_NewCreateMonitoredItems(pSM, subscription->subscriptionId, monitoredItemsReq,
                                                         monitoredItemCtxArray, appCtx);
            requestInStaMac = true;
        }

        /* Wait for the monitored items to be created */
        if (SOPC_STATUS_OK == status)
        {
            int count = 0;
            while (!SOPC_StaMac_IsError(pSM) && !SOPC_StaMac_PopMonItByAppCtx(pSM, appCtx) &&
                   count * CONNECTION_TIMEOUT_MS_STEP < SOPC_REQUEST_TIMEOUT_MS)
            {
                /* Release the lock so that the event handler can work properly while waiting */
                mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

                SOPC_Sleep(CONNECTION_TIMEOUT_MS_STEP);

                mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
                ++count;
            }
            /* When the server answers with a ServiceFault (e.g. request TimeoutHint lower than
             * SOPC_REQUEST_TIMEOUT_MS elapsed on server side), NOK is returned but the machine remains usable. */
            if (SOPC_StaMac_IsError(pSM))
            {
                status = SOPC_STATUS_NOK;
            }
            else if (count * CONNECTION_TIMEOUT_MS_STEP >= SOPC_REQUEST_TIMEOUT_MS)
            {
                status = SOPC_STATUS_TIMEOUT;
                SOPC_StaMac_StopsWithError(pSM, OpcUa_BadTimeout);
            }
            else if (!SOPC_IsGoodStatus(appCtx->serviceFaultResult))
            {
                /* ServiceFault received (e.g. Bad_Timeout when TimeoutHint elapsed on server side):
                   the request failed but the session remains usable */
                status = SOPC_STATUS_NOK;
            }
        }
        SOPC_Free(appCtx);

        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    // Free the provided request if the creation failed and request not provided to StaMac
    if (!requestInStaMac && NULL != monitoredItemsReq)
    {
        SOPC_EncodeableObject_Delete(monitoredItemsReq->encodeableType, (void**) &monitoredItemsReq);
    }

    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_Subscription_DeleteMonitoredItems(
    const SOPC_ClientHelper_Subscription* subscription,
    OpcUa_DeleteMonitoredItemsRequest* delMonitoredItemsReq,
    OpcUa_DeleteMonitoredItemsResponse* delMonitoredItemsResp)
{
    bool requestInStaMac = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    if (NULL == subscription || NULL == subscription->secureConnection || NULL == delMonitoredItemsReq)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    if (SOPC_STATUS_OK == status)
    {
        SOPC_DeleteMonitoredItems_Ctx* appCtx = NULL;

        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (subscription->secureConnection !=
            sopc_client_helper_config.secureConnections[subscription->secureConnection->secureConnectionIdx])
        {
            status = SOPC_STATUS_INVALID_STATE;
        }
        else if (!SOPC_ClientHelperInternal_HasSubscription(subscription))
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        if (SOPC_STATUS_OK == status)
        {
            appCtx = SOPC_Calloc(1, sizeof(*appCtx));
            if (NULL != appCtx)
            {
                appCtx->Results = delMonitoredItemsResp;
            }
            else
            {
                status = SOPC_STATUS_OUT_OF_MEMORY;
            }
        }

        SOPC_StaMac_Machine* pSM = subscription->secureConnection->stateMachine;

        /* Delete the monitored items and wait for its deletion */
        if (SOPC_STATUS_OK == status)
        {
            status =
                SOPC_StaMac_NewDeleteMonitoredItems(pSM, subscription->subscriptionId, delMonitoredItemsReq, appCtx);
            requestInStaMac = true;
        }

        /* Wait for the monitored items to be created */
        if (SOPC_STATUS_OK == status)
        {
            int count = 0;
            while (!SOPC_StaMac_IsError(pSM) && !SOPC_StaMac_PopDeleteMonItByAppCtx(pSM, appCtx) &&
                   count * CONNECTION_TIMEOUT_MS_STEP < SOPC_REQUEST_TIMEOUT_MS)
            {
                /* Release the lock so that the event handler can work properly while waiting */
                mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

                SOPC_Sleep(CONNECTION_TIMEOUT_MS_STEP);

                mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
                ++count;
            }
            /* When the server answers with a ServiceFault (e.g. request TimeoutHint lower than
             * SOPC_REQUEST_TIMEOUT_MS elapsed on server side), NOK is returned but the machine remains usable. */
            if (SOPC_StaMac_IsError(pSM))
            {
                status = SOPC_STATUS_NOK;
            }
            else if (count * CONNECTION_TIMEOUT_MS_STEP >= SOPC_REQUEST_TIMEOUT_MS)
            {
                status = SOPC_STATUS_TIMEOUT;
                SOPC_StaMac_StopsWithError(pSM, OpcUa_BadTimeout);
            }
            else if (!SOPC_IsGoodStatus(appCtx->serviceFaultResult))
            {
                /* ServiceFault received (e.g. Bad_Timeout when TimeoutHint elapsed on server side):
                   the request failed but the session remains usable */
                status = SOPC_STATUS_NOK;
            }
        }
        SOPC_Free(appCtx);

        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
    }

    // Free the provided request if the deletion failed and request not provided to StaMac
    if (!requestInStaMac && NULL != delMonitoredItemsReq)
    {
        SOPC_EncodeableObject_Delete(delMonitoredItemsReq->encodeableType, (void**) &delMonitoredItemsReq);
    }

    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_DeleteSubscription(SOPC_ClientHelper_Subscription** ppSubscription)
{
    if (NULL == ppSubscription || NULL == *ppSubscription || NULL == (*ppSubscription)->secureConnection)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ClientInternal_IsInitialized())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ClientHelper_Subscription* subscription = *ppSubscription;

    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (subscription->secureConnection !=
        sopc_client_helper_config.secureConnections[subscription->secureConnection->secureConnectionIdx])
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    SOPC_StaMac_Machine* pSM = subscription->secureConnection->stateMachine;

    if (SOPC_STATUS_OK == status)
    {
        if (SOPC_ClientHelperInternal_HasSubscription(subscription))
        {
            status = SOPC_StaMac_DeleteSubscription(pSM, subscription->subscriptionId);
        }
        else
        {
            status = SOPC_STATUS_INVALID_STATE;
        }
    }

    /* Wait for the subscription to be deleted */
    if (SOPC_STATUS_OK == status)
    {
        int count = 0;
        while (!SOPC_StaMac_IsError(pSM) && SOPC_ClientHelperInternal_HasSubscription(subscription) &&
               count * CONNECTION_TIMEOUT_MS_STEP < SOPC_REQUEST_TIMEOUT_MS)
        {
            mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
            SOPC_Sleep(CONNECTION_TIMEOUT_MS_STEP);

            mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);
            ++count;
        }
        /* When the server answers with a ServiceFault (e.g. request TimeoutHint lower than
         * SOPC_REQUEST_TIMEOUT_MS elapsed on server side), NOK is returned but the machine remains usable. */
        if (SOPC_StaMac_IsError(pSM))
        {
            status = SOPC_STATUS_NOK;
        }
        else if (count * CONNECTION_TIMEOUT_MS_STEP >= SOPC_REQUEST_TIMEOUT_MS)
        {
            status = SOPC_STATUS_TIMEOUT;
            SOPC_StaMac_StopsWithError(pSM, OpcUa_BadTimeout);
        }
        else if (SOPC_ClientHelperInternal_HasSubscription(subscription) ||
                 !SOPC_IsGoodStatus(SOPC_StaMac_GetSubscriptionServiceFault(pSM)))
        {
            status = SOPC_STATUS_NOK;
        }
    }

    // Free the subscription context (owned by the subscription instance)
    if (NULL != subscription->reqCtx)
    {
        SOPC_ClientHelperInternal_GenReqCtx_ClearAndFree(subscription->reqCtx);
        subscription->reqCtx = NULL;
    }

    // Reset reference from secure connection to the created subscription
    SOPC_SLinkedList_RemoveFromValuePtr(subscription->secureConnection->subscriptions, (uintptr_t) subscription);

    // Unregister the notification context if there's no active subscription
    if (SOPC_STATUS_OK == status && !SOPC_StaMac_HasAnySubscription(pSM))
    {
        status = SOPC_StaMac_NewConfigureNotificationCallback(pSM, NULL);
    }

    mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

    SOPC_Free(subscription);
    *ppSubscription = NULL;

    return status;
}

// Subscription related: configure internal subscription id for authorized subscription services
// through API subscription service call
static void* SOPC_ClientHelperInternal_ConfigAndFilterService(const SOPC_ClientHelper_Subscription* subscription,
                                                              void* request)
{
    SOPC_EncodeableType* encType = *(SOPC_EncodeableType**) request;
    if (&OpcUa_ModifySubscriptionRequest_EncodeableType == encType)
    {
        ((OpcUa_ModifySubscriptionRequest*) request)->SubscriptionId = subscription->subscriptionId;
    }
    else if (&OpcUa_SetPublishingModeRequest_EncodeableType == encType)
    {
        OpcUa_SetPublishingModeRequest* setPubModeReq = (OpcUa_SetPublishingModeRequest*) request;
        if (setPubModeReq->NoOfSubscriptionIds <= 0 && NULL == setPubModeReq->SubscriptionIds)
        {
            // No subscription identifier provided: allocate it (allocation failure reported as invalid parameters)
            setPubModeReq->SubscriptionIds = SOPC_Calloc(1, sizeof(*setPubModeReq->SubscriptionIds));
            if (NULL == setPubModeReq->SubscriptionIds)
            {
                return NULL;
            }
            setPubModeReq->NoOfSubscriptionIds = 1;
        }
        // Only the subscription identifier is expected
        if (1 != setPubModeReq->NoOfSubscriptionIds || NULL == setPubModeReq->SubscriptionIds)
        {
            return NULL;
        }
        setPubModeReq->SubscriptionIds[0] = subscription->subscriptionId;
    }
    else if (&OpcUa_ModifyMonitoredItemsRequest_EncodeableType == encType)
    {
        ((OpcUa_ModifyMonitoredItemsRequest*) request)->SubscriptionId = subscription->subscriptionId;
    }
    else if (&OpcUa_SetMonitoringModeRequest_EncodeableType == encType)
    {
        ((OpcUa_SetMonitoringModeRequest*) request)->SubscriptionId = subscription->subscriptionId;
    }
    else if (&OpcUa_SetTriggeringRequest_EncodeableType == encType)
    {
        ((OpcUa_SetTriggeringRequest*) request)->SubscriptionId = subscription->subscriptionId;
    }
    else
    {
        // Do not accept not related to subscription requests
        // and do not accept, CreateSub, DeleteSub, TransferSub, Pub, RePub, CreateMI, DeleteMI
        return NULL;
    }
    return request;
}

static SOPC_ReturnStatus SOPC_ClientHelper_Subscription_SyncAndAsyncRequest(
    const SOPC_ClientHelper_Subscription* subscription,
    void* subOrMIrequest,
    bool isSync,
    void** subOrMIresponse,
    uintptr_t asyncUserCtx)
{
    bool requestServiceCalled = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    if (NULL == subscription || NULL == subscription->secureConnection || NULL == subOrMIrequest ||
        (isSync && NULL == subOrMIresponse))
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (SOPC_STATUS_OK == status && !SOPC_ClientInternal_IsInitialized())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }

    if (SOPC_STATUS_OK == status)
    {
        SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (subscription->secureConnection !=
            sopc_client_helper_config.secureConnections[subscription->secureConnection->secureConnectionIdx])
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        void* request = NULL;
        SOPC_ClientConnection* secureConnection = subscription->secureConnection;

        if (SOPC_STATUS_OK == status)
        {
            request = SOPC_ClientHelperInternal_ConfigAndFilterService(subscription, subOrMIrequest);
            if (NULL == request)
            {
                status = SOPC_STATUS_INVALID_PARAMETERS;
            }
        }

        /* Release the lock before calling the service:
         * the event handler needs it to process the response while waiting for it (synchronous case) */
        mutStatus = SOPC_Mutex_Unlock(&sopc_client_helper_config.configMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutStatus);

        if (SOPC_STATUS_OK == status)
        {
            /* Do not apply the generic service filter: it forbids the services on subscriptions managed by the
             * client wrapper, whereas the request was already filtered and configured for this subscription */
            status = SOPC_ClientHelperInternal_Service(isSync, secureConnection, request, subOrMIresponse, asyncUserCtx,
                                                       NULL, false);
            requestServiceCalled = true;
        }
    }

    // Free the provided request if the deletion failed and request not provided to Service* function
    if (!requestServiceCalled && NULL != subOrMIrequest)
    {
        SOPC_EncodeableObject_Delete(*(SOPC_EncodeableType**) subOrMIrequest, (void**) &subOrMIrequest);
    }

    return status;
}

SOPC_ReturnStatus SOPC_ClientHelper_Subscription_SyncService(const SOPC_ClientHelper_Subscription* subscription,
                                                             void* subOrMIrequest,
                                                             void** subOrMIresponse)
{
    return SOPC_ClientHelper_Subscription_SyncAndAsyncRequest(subscription, subOrMIrequest, true, subOrMIresponse, 0);
}

SOPC_ReturnStatus SOPC_ClientHelper_Subscription_AsyncService(const SOPC_ClientHelper_Subscription* subscription,
                                                              void* subOrMIrequest,
                                                              uintptr_t userContext)
{
    return SOPC_ClientHelper_Subscription_SyncAndAsyncRequest(subscription, subOrMIrequest, false, NULL, userContext);
}
