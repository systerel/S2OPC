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

#include <signal.h>
#include <stdlib.h>
#include <string.h>

#include "libs2opc_common_config.h"
#include "libs2opc_common_internal.h"
#include "libs2opc_server.h"
#include "libs2opc_server_diagnostics.h"
#include "libs2opc_server_internal.h"

#include "opcua_identifiers.h"
#include "opcua_statuscodes.h"

#include "sopc_assert.h"
#include "sopc_atomic.h"
#include "sopc_buffer.h"
#include "sopc_encodeabletype.h"
#include "sopc_internal_app_dispatcher.h"
#include "sopc_logger.h"
#include "sopc_macros.h"
#include "sopc_mem_alloc.h"
#include "sopc_threads.h"
#include "sopc_time_reference.h"
#include "sopc_toolkit_async_api.h"
#include "sopc_types.h"

// Periodic timeout used to check for catch signal or for updating seconds shutdown counter
#define UPDATE_TIMEOUT_MS 500

// Flag used on sig stop
static int32_t stopServer = 0;

/*
 * Management of Ctrl-C to stop the server (callback on stop signal)
 */
static void SOPC_HelperInternal_StopSignal(int sig)
{
    /* avoid unused parameter compiler warning */
    SOPC_UNUSED_ARG(sig);

    /*
     * Signal steps:
     * - 1st signal: activate server shutdown phase of OPC UA server
     * - 2rd signal: abrupt exit with error code '1'
     */
    if (stopServer > 0)
    {
        exit(1);
    }
    else
    {
        stopServer++;
    }
}

// Creates an helper context containing user context to associate with a sent request
static SOPC_HelperConfigInternal_Ctx* SOPC_HelperConfigInternalCtx_Create(uintptr_t userContext,
                                                                          SOPC_App_Com_Event event)
{
    SOPC_HelperConfigInternal_Ctx* ctx = SOPC_Calloc(1, sizeof(SOPC_HelperConfigInternal_Ctx));
    if (NULL != ctx)
    {
        ctx->userContext = userContext;
        ctx->event = event;
    }
    return ctx;
}

static void SOPC_ServerInternal_DeleteLocalRequest(void* request)
{
    if (NULL != request)
    {
        SOPC_ReturnStatus delStatus = SOPC_EncodeableObject_Delete(*(SOPC_EncodeableType**) request, &request);
        SOPC_UNUSED_RESULT(delStatus);
    }
}

static SOPC_ReturnStatus SOPC_ServerInternal_InternalLocalServiceAsync(SOPC_LocalServiceAsyncResp_Fct* asyncRespCb,
                                                                       void* request,
                                                                       uintptr_t userCtx,
                                                                       bool isInternal,
                                                                       const char* errorMsg,
                                                                       bool isPrio)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    bool sendResult = false;
    SOPC_HelperConfigInternal_Ctx* ctx = NULL;
    if (!(SOPC_ServerInternal_IsStarted() || SOPC_ServerInternal_IsStopping()))
    {
        status = SOPC_STATUS_INVALID_STATE;
    }
    else if (NULL == request)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (SOPC_STATUS_OK == status)
    {
        ctx = SOPC_HelperConfigInternalCtx_Create(userCtx, SE_LOCAL_SERVICE_RESPONSE);
        status = (NULL == ctx) ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK;
    }
    if (SOPC_STATUS_OK == status)
    {
        // Store the context in the list of pending local service requests (to manage unanswered requests on clear)
        SOPC_Mutex_Lock(&sopc_server_helper_config.stateMutex);
        uintptr_t addedCtx =
            SOPC_SLinkedList_Append(sopc_server_helper_config.localServiceListReqCtxList, 0, (uintptr_t) ctx);
        SOPC_Mutex_Unlock(&sopc_server_helper_config.stateMutex);
        if ((SOPC_HelperConfigInternal_Ctx*) addedCtx != ctx)
        {
            status = SOPC_STATUS_OUT_OF_MEMORY;
        }
        else
        {
            ctx->eventCtx.localService.customAsyncRespCb = asyncRespCb;
            ctx->eventCtx.localService.isHelperInternal = isInternal;
            ctx->eventCtx.localService.internalErrorMsg = errorMsg;
            sendResult = SOPC_ToolkitServer_AsyncLocalServiceRequest(sopc_server_helper_config.endpointIndexes[0],
                                                                     request, (uintptr_t) ctx, isPrio);
            status = sendResult ? SOPC_STATUS_OK : SOPC_STATUS_INVALID_STATE;
            if (!sendResult)
            {
                SOPC_Mutex_Lock(&sopc_server_helper_config.stateMutex);
                SOPC_SLinkedList_RemoveFromValuePtr(sopc_server_helper_config.localServiceListReqCtxList,
                                                    (uintptr_t) ctx);
                SOPC_Mutex_Unlock(&sopc_server_helper_config.stateMutex);
            }
        }
    }
    if (SOPC_STATUS_OK != status)
    {
        SOPC_Free(ctx);
    }
    if (!sendResult)
    {
        SOPC_ServerInternal_DeleteLocalRequest(request);
    }
    return status;
}

bool SOPC_ServerInternal_LocalServiceAsync(SOPC_LocalServiceAsyncResp_Fct* asyncRespCb,
                                           void* request,
                                           uintptr_t userCtx,
                                           const char* errorMsg,
                                           bool isPrio)
{
    SOPC_ReturnStatus status =
        SOPC_ServerInternal_InternalLocalServiceAsync(asyncRespCb, request, userCtx, true, errorMsg, isPrio);
    return (SOPC_STATUS_OK == status);
}

bool SOPC_ServerInternal_GetKeyPassword(char** outPassword)
{
    if (NULL == sopc_server_helper_config.getServerKeyPassword)
    {
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                               "The following user callback is missing: SOPC_GetServerKeyPassword_Fct");
        return false;
    }
    bool res = sopc_server_helper_config.getServerKeyPassword(outPassword);
    return res;
}

void SOPC_ServerInternal_SyncLocalServiceCb(SOPC_EncodeableType* encType,
                                            void* response,
                                            SOPC_HelperConfigInternal_Ctx* helperCtx)
{
    struct LocalServiceCtx* ls = &(helperCtx->eventCtx.localService);
    // Helper internal call to internal services are always using asynchronous way
    SOPC_ASSERT(!ls->isHelperInternal);
    SOPC_Mutex_Lock(&sopc_server_helper_config.syncLocalServiceMutex);
    // Check synchronous response id is the one expected
    if (ls->syncId != sopc_server_helper_config.syncLocalServiceId)
    {
        SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                 "Received unexpected synchronous local service response: %s",
                                 SOPC_EncodeableType_GetName(encType));
    }
    else
    {
        // Move content of response into synchronous response to avoid deallocation on return by toolkit
        SOPC_ReturnStatus status = SOPC_EncodeableObject_Create(encType, &sopc_server_helper_config.syncResp);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_EncodeableObject_Move(sopc_server_helper_config.syncResp, response);
        }
        if (SOPC_STATUS_OK != status)
        {
            SOPC_EncodeableObject_Delete(encType, &sopc_server_helper_config.syncResp);
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "Issue %d treating synchronous local service response: %s", (int) status,
                                   SOPC_EncodeableType_GetName(encType));
        }
        else
        {
            SOPC_Condition_SignalAll(&sopc_server_helper_config.syncLocalServiceCond);
        }
    }
    SOPC_Mutex_Unlock(&sopc_server_helper_config.syncLocalServiceMutex);
}

// Callback dedicated to runtime variable update treatment: check received response is correct or trace error
void SOPC_HelperInternal_RuntimeVariableSetResponseCb(SOPC_EncodeableType* encType, void* response, uintptr_t context)
{
    SOPC_HelperConfigInternal_Ctx* helperCtx = (SOPC_HelperConfigInternal_Ctx*) context;

    //  In case a ::SOPC_ServerConfigHelper_Clear call is ongoing,
    //  NULL is provided only to be able to clear the context
    if (NULL == encType)
    {
        void* vwriteReqCtx = (NULL != helperCtx ? (void*) helperCtx->userContext : NULL);
        if (NULL != vwriteReqCtx)
        {
            OpcUa_WriteRequest_Clear(vwriteReqCtx);
            SOPC_Free(vwriteReqCtx);
        }
        // Response is always NULL in this case
        SOPC_ASSERT(NULL == response);
        return;
    }

    if (&OpcUa_WriteResponse_EncodeableType != encType)
    {
        // A ServiceFault might be received when the Services queue is busy
        if (&OpcUa_ServiceFault_EncodeableType == encType)
        {
            OpcUa_ServiceFault* serviceFault = (OpcUa_ServiceFault*) response;
            SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                     "Error while updating address space ServiceFault received: %" PRIX32,
                                     serviceFault->ResponseHeader.ServiceResult);
        }
        else
        {
            SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                     "Error while updating address space, unexpected response type received: %s",
                                     encType->TypeName);
        }
        void* vwriteReqCtx = (NULL != helperCtx ? (void*) helperCtx->userContext : NULL);
        if (NULL != vwriteReqCtx)
        {
            OpcUa_WriteRequest_Clear(vwriteReqCtx);
            SOPC_Free(vwriteReqCtx);
        }
        return;
    }

    OpcUa_WriteResponse* writeResp = (OpcUa_WriteResponse*) response;
    OpcUa_WriteRequest* writeReqCtx = (OpcUa_WriteRequest*) helperCtx->userContext;
    // ok is false only on unexpected failure: a node absent from the address space (BadNodeIdUnknown) is expected
    bool ok = (SOPC_IsGoodStatus(writeResp->ResponseHeader.ServiceResult));
    int32_t nbAbsentNodes = 0;

    for (int32_t i = 0; i < writeResp->NoOfResults; ++i)
    {
        if (OpcUa_BadNodeIdUnknown == writeResp->Results[i])
        {
            nbAbsentNodes++;
        }
        else if (!SOPC_IsGoodStatus(writeResp->Results[i]))
        {
            ok = false;
        }
    }
    // Display warning if we have context information recorded
    if (!ok && NULL != helperCtx->eventCtx.localService.internalErrorMsg)
    {
        SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER, "Error while updating address space: %s",
                                 helperCtx->eventCtx.localService.internalErrorMsg);
    }
    // Display concerned node if we have the write context: warning on failure, debug for absent node
    if ((!ok || nbAbsentNodes > 0) && NULL != writeReqCtx)
    {
        for (int32_t i = 0; i < writeResp->NoOfResults && i < writeReqCtx->NoOfNodesToWrite; ++i)
        {
            if (!SOPC_IsGoodStatus(writeResp->Results[i]))
            {
                char* nodeIdStr = SOPC_NodeId_ToCString(&writeReqCtx->NodesToWrite[i].NodeId);
                if (OpcUa_BadNodeIdUnknown == writeResp->Results[i])
                {
                    SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                                           "- Runtime variable %s not present in address space: not written",
                                           nodeIdStr);
                }
                else
                {
                    SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                             "- Writing runtime variable %s failed with status 0x%" PRIX32, nodeIdStr,
                                             writeResp->Results[i]);
                }
                SOPC_Free(nodeIdStr);
            }
        }
    }

    if (NULL != writeReqCtx)
    {
        OpcUa_WriteRequest_Clear((void*) writeReqCtx);
        SOPC_Free(writeReqCtx);
    }
}

void SOPC_ServerInternal_AsyncLocalServiceCb(SOPC_EncodeableType* encType,
                                             void* response,
                                             SOPC_HelperConfigInternal_Ctx* helperCtx)
{
    struct LocalServiceCtx* ls = &helperCtx->eventCtx.localService;
    SOPC_LocalServiceAsyncResp_Fct* asyncCb = NULL;
    uintptr_t asyncCbCtx = 0;
    // Helper internal call to internal services are always using asynchronous way
    if (ls->isHelperInternal)
    {
        asyncCbCtx = (uintptr_t) helperCtx;
        SOPC_ASSERT(NULL != ls->customAsyncRespCb);
    }
    else
    {
        asyncCbCtx = helperCtx->userContext;
    }
    if (NULL != ls->customAsyncRespCb)
    {
        asyncCb = ls->customAsyncRespCb;
    }
    else if (NULL != sopc_server_helper_config.asyncRespCb)
    {
        asyncCb = sopc_server_helper_config.asyncRespCb;
    }
    if (NULL != asyncCb)
    {
        asyncCb(encType, response, asyncCbCtx);
    }
    else
    {
        SOPC_Logger_TraceError(
            SOPC_LOG_MODULE_CLIENTSERVER,
            "Received an asynchronous local service response without configured handler for response type %s."
            " Please check you configured an asynchronous local service response callback if you sent request.",
            SOPC_EncodeableType_GetName(encType));
    }
}

// Finalize the toolkit configuration based on helper configuration data.
// After this step configuration is not modifiable anymore.
static SOPC_ReturnStatus SOPC_HelperInternal_FinalizeToolkitConfiguration(void)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    const uint8_t nbEndpoints = sopc_server_helper_config.nbEndpoints;

    // Lock the helper state (verification and finalization of configuration)
    if (SOPC_STATUS_OK == status)
    {
        bool res = SOPC_ServerInternal_CheckConfigAndSetConfiguredState();
        status = (res ? SOPC_STATUS_OK : SOPC_STATUS_INVALID_STATE);
    }

    uint32_t* endpointIndexes = NULL;
    bool* endpointClosed = NULL;

    if (SOPC_STATUS_OK == status)
    {
        endpointIndexes = SOPC_Calloc((size_t) nbEndpoints, sizeof(uint32_t));
        endpointClosed = SOPC_Calloc((size_t) nbEndpoints, sizeof(bool));
        status = (NULL == endpointIndexes || NULL == endpointClosed) ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK;
    }

    for (uint8_t i = 0; SOPC_STATUS_OK == status && i < nbEndpoints; i++)
    {
        uint32_t epIdx = SOPC_ToolkitServer_AddEndpointConfig(sopc_server_helper_config.endpoints[i]);
        if (epIdx > 0)
        {
            endpointIndexes[i] = epIdx;
        }
        else
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "Error configuring endpoint %" PRIu8
                                   ": %s."
                                   " Please check associated configuration data is coherent and complete.",
                                   i, sopc_server_helper_config.endpoints[i]->endpointURL);
            status = SOPC_STATUS_NOK;
        }
    }

    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ToolkitServer_Configured();
    }

    if (SOPC_STATUS_OK == status)
    {
        sopc_server_helper_config.nbEndpoints = nbEndpoints;
        sopc_server_helper_config.endpointIndexes = endpointIndexes;
        sopc_server_helper_config.endpointClosed = endpointClosed;
    }
    else
    {
        SOPC_Free(endpointIndexes);
        SOPC_Free(endpointClosed);
    }

    return status;
}

static SOPC_ReturnStatus SOPC_HelperInternal_SendWriteRequestWithCopyInCtx(SOPC_LocalServiceAsyncResp_Fct* asyncRespCb,
                                                                           OpcUa_WriteRequest* writeRequest,
                                                                           const char* errorMsg)
{
    SOPC_ReturnStatus status = SOPC_STATUS_INVALID_PARAMETERS;
    if (NULL != writeRequest)
    {
        OpcUa_WriteRequest* writeRequestCopyCtx = NULL;
        status = SOPC_EncodeableObject_Create(&OpcUa_WriteRequest_EncodeableType, (void**) &writeRequestCopyCtx);

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_EncodeableObject_Copy(&OpcUa_WriteRequest_EncodeableType, writeRequestCopyCtx, writeRequest);
        }
        if (SOPC_STATUS_OK == status)
        {
            bool res = SOPC_ServerInternal_LocalServiceAsync(asyncRespCb, writeRequest, (uintptr_t) writeRequestCopyCtx,
                                                             errorMsg, false);
            if (!res)
            {
                status = SOPC_STATUS_NOK;
                SOPC_EncodeableObject_Delete(&OpcUa_WriteRequest_EncodeableType, (void**) &writeRequestCopyCtx);
            }
        }
        else
        {
            OpcUa_WriteRequest_Clear(writeRequest);
            SOPC_Free(writeRequest);
            SOPC_EncodeableObject_Delete(&OpcUa_WriteRequest_EncodeableType, (void**) &writeRequestCopyCtx);
        }
    }

    return status;
}

static void SOPC_UpdateCurrentTime_EventHandler_Callback(SOPC_EventHandler* handler,
                                                         int32_t event,
                                                         uint32_t eltId,
                                                         uintptr_t params,
                                                         uintptr_t auxParam)
{
    SOPC_ASSERT(OpcUaId_Server_ServerStatus_CurrentTime == event);
    SOPC_ASSERT(OpcUaId_Server_ServerStatus_CurrentTime == eltId);
    SOPC_UNUSED_ARG(handler);
    SOPC_UNUSED_ARG(params);
    SOPC_UNUSED_ARG(auxParam);

    OpcUa_WriteRequest* writeRequest =
        SOPC_RuntimeVariables_UpdateCurrentTimeWriteRequest(&sopc_server_helper_config.runtimeVariables);

    if (NULL != writeRequest)
    {
        bool res = SOPC_ServerInternal_LocalServiceAsync(
            SOPC_HelperInternal_RuntimeVariableSetResponseCb, writeRequest, (uintptr_t) NULL,
            "Updating server status current time runtime variables of server information nodes failed."
            " Please check address space content includes necessary base information nodes.",
            false);
        SOPC_UNUSED_RESULT(res);
    }
}

// Build and update server runtime variables (Server node info) and request to open all endpoints of the server
static SOPC_ReturnStatus SOPC_HelperInternal_OpenEndpoints(void)
{
    if (0 == sopc_server_helper_config.nbEndpoints)
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    // Set runtime variable
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    SOPC_S2OPC_Config* pConfig = SOPC_CommonHelper_GetConfiguration();

    /* Note: runtime variables diagnostics are not modified, they are kept across server restarts and may still be
     * updated by the services thread (subscriptions closed after a server stop) */
    if (NULL == sopc_server_helper_config.buildInfo)
    {
        SOPC_RuntimeVariables_BuildDefault(SOPC_ToolkitConfig_GetBuildInfo(), &pConfig->serverConfig,
                                           &sopc_server_helper_config.runtimeVariables);
    }
    else
    {
        SOPC_RuntimeVariables_Build(sopc_server_helper_config.buildInfo, &pConfig->serverConfig,
                                    &sopc_server_helper_config.runtimeVariables);
    }

    /* Diagnostics hooks set before endpoints opening;
     * diagnostics values are written only on first start since configuration or if not supported */
    const bool withDiagnostics = SOPC_ServerInternal_DiagnosticsStart();

    OpcUa_WriteRequest* writeRequest =
        SOPC_RuntimeVariables_BuildWriteRequest(&sopc_server_helper_config.runtimeVariables, withDiagnostics);

    if (NULL != writeRequest)
    {
        status = SOPC_HelperInternal_SendWriteRequestWithCopyInCtx(
            &SOPC_HelperInternal_RuntimeVariableSetResponseCb, writeRequest,
            "Setting runtime variables of server build information nodes failed."
            " Please check address space content includes necessary base information nodes.");

        if (SOPC_STATUS_OK == status && 0 != sopc_server_helper_config.configuredCurrentTimeRefreshIntervalMs)
        {
            SOPC_EventHandler* currentTimeHandler =
                SOPC_EventHandler_Create(SOPC_App_GetLooper(), SOPC_UpdateCurrentTime_EventHandler_Callback);
            SOPC_LooperEvent currentTimeEvent = {OpcUaId_Server_ServerStatus_CurrentTime,
                                                 OpcUaId_Server_ServerStatus_CurrentTime, 0, 0};
            uint32_t currentTimeTimerId = SOPC_EventTimer_CreatePeriodic(
                currentTimeHandler, currentTimeEvent, sopc_server_helper_config.configuredCurrentTimeRefreshIntervalMs);
            if (0 == currentTimeTimerId)
            {
                SOPC_Logger_TraceWarning(
                    SOPC_LOG_MODULE_CLIENTSERVER,
                    "Timer creation to update server status current time failed, it will not be updated.");
            }
            sopc_server_helper_config.currentTimeRefreshTimerId = currentTimeTimerId;
        }
    }
    else
    {
        status = SOPC_STATUS_OUT_OF_MEMORY;
    }

    // Open the endpoints
    if (SOPC_STATUS_OK == status)
    {
        for (uint8_t i = 0; i < sopc_server_helper_config.nbEndpoints; i++)
        {
            SOPC_ToolkitServer_AsyncOpenEndpoint(sopc_server_helper_config.endpointIndexes[i]);
        }
    }

    return status;
}

// Update the server node shutdown information for shutdown phase (state and shutdown countdown)
// Returns when shutdown countdown is terminated
static void SOPC_HelperInternal_ShutdownPhaseServer(void)
{
    // Stop the current time update timer
    SOPC_EventTimer_Cancel(sopc_server_helper_config.currentTimeRefreshTimerId);
    sopc_server_helper_config.currentTimeRefreshTimerId = 0;

    // The OPC UA server indicates it will shutdown during a few seconds and then actually stop

    SOPC_Server_RuntimeVariables* runtime_vars = &sopc_server_helper_config.runtimeVariables;
    // From part 5: "The server has shut down or is in the process of shutting down."
    runtime_vars->server_state = OpcUa_ServerState_Shutdown;
    SOPC_ReturnStatus status = SOPC_String_AttachFromCstring(&runtime_vars->shutdownReason.defaultLocale, "");
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_AttachFromCstring(&runtime_vars->shutdownReason.defaultText, "Requested shutdown");
    }
    if (SOPC_STATUS_OK != status)
    {
        return;
    }

    SOPC_TimeReference targetTime = SOPC_TimeReference_GetCurrent() +
                                    (SOPC_TimeReference) sopc_server_helper_config.configuredSecondsTillShutdown * 1000;
    bool targetTimeReached = false;
    uint32_t remainingSecondsTillShutdown = sopc_server_helper_config.configuredSecondsTillShutdown;

    do
    {
        // Update the seconds till shutdown value
        runtime_vars->secondsTillShutdown = remainingSecondsTillShutdown;
        OpcUa_WriteRequest* writeRequest = SOPC_RuntimeVariables_BuildUpdateServerStatusWriteRequest(runtime_vars);

        status = SOPC_HelperInternal_SendWriteRequestWithCopyInCtx(
            &SOPC_HelperInternal_RuntimeVariableSetResponseCb, writeRequest,
            "Updating runtime variables of server status nodes failed");

        // Evaluation of seconds till shutdown
        SOPC_TimeReference currentTime = SOPC_TimeReference_GetCurrent();
        if (currentTime < targetTime)
        {
            SOPC_Sleep(UPDATE_TIMEOUT_MS);
            remainingSecondsTillShutdown = (uint32_t)((targetTime - currentTime) / 1000);
        }
        else
        {
            targetTimeReached = true;
        }
    } while (SOPC_STATUS_OK == status && !targetTimeReached);
    if (SOPC_STATUS_OK != status)
    {
        // Log a warning message in the case of an internal write error
        SOPC_Logger_TraceWarning(
            SOPC_LOG_MODULE_CLIENTSERVER,
            "Failed to call internal write to update the runtime variables of server status nodes. Status = %d",
            status);
    }
}

// Request to close all endpoints of the server
static void SOPC_HelperInternal_ActualShutdownServer(void)
{
    for (uint8_t i = 0; i < sopc_server_helper_config.nbEndpoints; i++)
    {
        SOPC_ToolkitServer_AsyncCloseEndpoint(sopc_server_helper_config.endpointIndexes[i]);
    }
    SOPC_ToolkitServer_AsyncCloseSessions(0, true);
}

SOPC_ReturnStatus SOPC_ServerHelper_StartServer(SOPC_ServerStopped_Fct* stoppedCb)
{
    if (NULL == stoppedCb)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    else if (&SOPC_ServerInternal_SyncServerStoppedCb == stoppedCb) // Used for internal call from Serve() only
    {
        stoppedCb = NULL; // No user defined callback in this case
    }
    bool isConfiguring = SOPC_ServerInternal_IsConfiguring();
    bool isStopped = SOPC_ServerInternal_IsStopped();
    if (!isConfiguring && !isStopped)
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    sopc_server_helper_config.userStoppedCb = stoppedCb;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (isConfiguring)
    {
        // Finalize the configuration if the server is in configuring phase
        status = SOPC_HelperInternal_FinalizeToolkitConfiguration();
    }
    // Set started stated prior to call OpenEndpoints to ensure event callback is already active
    if (SOPC_STATUS_OK == status && !SOPC_ServerInternal_SetStartedState())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_HelperInternal_OpenEndpoints();
    }

    return status;
}

void SOPC_ServerInternal_ClosedEndpoint(uint32_t epConfigIdx, SOPC_ReturnStatus status)
{
    uint8_t nbEndpoints = sopc_server_helper_config.nbEndpoints;
    bool allEndpointsClosed = true;
    if (SOPC_STATUS_OK != status && SOPC_STATUS_OK == sopc_server_helper_config.serverStoppedStatus)
    {
        // Only keep the fist error status notified, but all errors are logged below.
        sopc_server_helper_config.serverStoppedStatus = status;
    }
    for (uint8_t i = 0; i < nbEndpoints; i++)
    {
        if (epConfigIdx == sopc_server_helper_config.endpointIndexes[i])
        {
            if (SOPC_STATUS_OK != status && !sopc_server_helper_config.endpointClosed[i])
            {
                // Log an error on first endpoint close event if it is an error status
                SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "Endpoint number %" PRIu8 " closed with error status: %d", i, status);
            }

            sopc_server_helper_config.endpointClosed[i] = true;
        }
        allEndpointsClosed &= sopc_server_helper_config.endpointClosed[i];
    }
    if (allEndpointsClosed)
    {
        if (SOPC_ServerInternal_IsStarted())
        {
            /* All endpoints closed without stop request (e.g. listener failure): close the sessions as on shutdown.
             * Requested prior to stopped state and callback: a new start is treated after it by services. */
            SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                     "All endpoints closed without stop request: closing all sessions.");
            SOPC_ToolkitServer_AsyncCloseSessions(0, true);
        }
        // Server is considered stopped when no client connection possible anymore
        SOPC_UNUSED_RESULT(SOPC_ServerInternal_SetStoppedState());
        SOPC_ServerInternal_SyncServerStoppedCb(sopc_server_helper_config.serverStoppedStatus);
    }
}

// server stop function used when server running with ::SOPC_ServerHelper_Serve
static void SOPC_HelperInternal_SyncServerAsyncStop(bool allEndpointsAlreadyClosed)
{
    // use condition variable and let ::SOPC_ServerHelper_Serve manage shutdown
    SOPC_ReturnStatus status = SOPC_Mutex_Lock(&sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    if (allEndpointsAlreadyClosed)
    {
        // Case in which server is stopping because all endpoints were closed before server requested to stop
        sopc_server_helper_config.syncServeStopData.serverAllEndpointsClosed = true;
    }
    SOPC_Atomic_Int_Set(&sopc_server_helper_config.syncServeStopData.serverRequestedToStop, true);
    status = SOPC_Condition_SignalAll(&sopc_server_helper_config.syncServeStopData.serverStoppedCond);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    status = SOPC_Mutex_Unlock(&sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
}

// server stopped callback used for synchronous stop
void SOPC_ServerInternal_SyncServerStoppedCb(SOPC_ReturnStatus stopStatus)
{
    if (SOPC_STATUS_OK != stopStatus)
    {
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER, "Endpoint closed with error status: %d", stopStatus);
    }
    SOPC_HelperInternal_SyncServerAsyncStop(true);

    // Call the user defined callback when server is stopped (if applicable)
    if (NULL != sopc_server_helper_config.userStoppedCb)
    {
        sopc_server_helper_config.userStoppedCb(stopStatus);
    }
}

#if S2OPC_HAS_AUDITING

/** Constants used for audit. */
static const SOPC_NodeId ServerObject_NodeId = SOPC_NS0_NUMERIC_NODEID(OpcUaId_Server);

static void event_ForEachVar_Fct(const char* qnPath,
                                 SOPC_Variant* var,
                                 const SOPC_NodeId* dataType,
                                 int32_t valueRank,
                                 uintptr_t user_data)
{
    SOPC_UNUSED_ARG(var);
    SOPC_UNUSED_ARG(dataType);
    SOPC_UNUSED_ARG(valueRank);
    SOPC_Buffer* buff = (SOPC_Buffer*) user_data;
    // Insert separator (except on first element)
    if (0 != buff->length)
    {
        SOPC_Buffer_PrintCString(buff, ", ");
    }

    // Insert "key":"value"
    SOPC_Buffer_PrintCString(buff, "\"");
    SOPC_Buffer_PrintCString(buff, qnPath);
    SOPC_Buffer_PrintCString(buff, "\":\"");
    SOPC_ReturnStatus status = SOPC_Variant_Dump(buff, var);
    if (SOPC_STATUS_OK != status)
    {
        SOPC_Buffer_PrintCString(buff, "<Invalid Variant>");
    }
    SOPC_Buffer_PrintCString(buff, "\"");
}

/**
 * Allocates a ::SOPC_Buffer and fills it with a JSON-like rendering.
 * Returns NULL in case of error. Otherwise, the buffer will always be NULL-terminated.
 * The caller must clear the returned buffer with SOPC_Buffer_Delete after use.
 */
static SOPC_Buffer* event_To_JSON(SOPC_Event* event)
{
    SOPC_Buffer* buff = SOPC_Buffer_Create(SOPC_LOG_MAX_USER_LINE_LENGTH);
    if (NULL == buff)
    {
        return NULL;
    }

    SOPC_Event_ForEachVar(event, &event_ForEachVar_Fct, (uintptr_t) buff);
    uint32_t pos = (buff->position < buff->maximum_size ? buff->position : buff->length - 1);
    buff->data[pos] = 0;
    return buff;
}

SOPC_ReturnStatus SOPC_ServerInternal_TriggerAuditEvent(SOPC_Event* event)
{
    SOPC_Log_Instance* pEntry = SOPC_Audit_LogEntry();
    if (NULL != pEntry)
    {
        // Convert the event into a JSON-like string.
        SOPC_Buffer* line = event_To_JSON(event);
        if (line != NULL)
        {
            SOPC_Log_Trace(pEntry, SOPC_LOG_LEVEL_INFO, "{%s}", (const char*) line->data);
            SOPC_Buffer_Delete(line);
        }
    }
    return SOPC_ServerHelper_TriggerEvent(&ServerObject_NodeId, event, 0, 0, 0);
}

#else

SOPC_ReturnStatus SOPC_ServerInternal_TriggerAuditEvent(SOPC_Event* event)
{
    SOPC_UNUSED_ARG(event);
    return SOPC_STATUS_NOT_SUPPORTED;
}
#endif // S2OPC_HAS_AUDITING

static void SOPC_ServerInternal_SynchShutdown(void)
{
    // Shutdown phase
    SOPC_HelperInternal_ShutdownPhaseServer();
    // Closing endpoints
    SOPC_HelperInternal_ActualShutdownServer();

    // Wait for all endpoints to close
    SOPC_ReturnStatus mutStatus = SOPC_Mutex_Lock(&sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
    while (SOPC_STATUS_OK == mutStatus && !sopc_server_helper_config.syncServeStopData.serverAllEndpointsClosed)
    {
        mutStatus = SOPC_Mutex_UnlockAndWaitCond(&sopc_server_helper_config.syncServeStopData.serverStoppedCond,
                                                 &sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
    }
    mutStatus = SOPC_Mutex_Unlock(&sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
    SOPC_UNUSED_RESULT(mutStatus);
}

SOPC_ReturnStatus SOPC_ServerHelper_StopServer(void)
{
    if (!SOPC_ServerInternal_SetStoppingState())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (NULL == sopc_server_helper_config.userStoppedCb)
    {
        // Since server is running synchronously with ::SOPC_ServerHelper_Serve,
        // stop request is asynchronous here and synchronous in Serve function
        SOPC_HelperInternal_SyncServerAsyncStop(false);
    }
    else
    {
        // Since server was started using ::SOPC_ServerHelper_StartServer we shall shutdown in synchronous way here
        SOPC_ServerInternal_SynchShutdown();
    }

    return status;
}

SOPC_ReturnStatus SOPC_ServerHelper_Serve(bool catchSigStop)
{
    SOPC_ReturnStatus status = SOPC_ServerHelper_StartServer(SOPC_ServerInternal_SyncServerStoppedCb);
    // If failed to start return immediately
    if (SOPC_STATUS_OK != status)
    {
        return status;
    }

    if (catchSigStop)
    {
        // Install signal handler to close the server gracefully when server needs to stop
        signal(SIGINT, SOPC_HelperInternal_StopSignal);
        signal(SIGTERM, SOPC_HelperInternal_StopSignal);
    }

    // Waiting the server requested to stop
    if (catchSigStop)
    {
        // If we catch sig stop we have to check if the signal occurred regularly or if server is requested to stop
        // Note: we avoid recurrent use of mutex by accessing serverRequestedToStop in an atomic way
        while (!SOPC_Atomic_Int_Get(&sopc_server_helper_config.syncServeStopData.serverRequestedToStop) &&
               !SOPC_Atomic_Int_Get(&stopServer))
        {
            SOPC_Sleep(UPDATE_TIMEOUT_MS);
        }
    }
    else
    {
        status = SOPC_Mutex_Lock(&sopc_server_helper_config.syncServeStopData.serverStoppedMutex);

        // If we don't catch sig stop we only have to wait for signal on condition variable (no timeout)
        // Note: we do not need to access serverRequestedToStop in an atomic way since assignment is protected by mutex
        while (SOPC_STATUS_OK == status && !sopc_server_helper_config.syncServeStopData.serverRequestedToStop)
        {
            status = SOPC_Mutex_UnlockAndWaitCond(&sopc_server_helper_config.syncServeStopData.serverStoppedCond,
                                                  &sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
        }

        status = SOPC_Mutex_Unlock(&sopc_server_helper_config.syncServeStopData.serverStoppedMutex);
    }

    if (SOPC_STATUS_OK != status)
    {
        return status;
    }

    // Check if server is not already stopped before
    if (!SOPC_ServerInternal_IsStopped())
    {
        if (stopServer)
        {
            // Note: if stopping was not requested using StopServer API, set stopping state when force by sig stop
            SOPC_UNUSED_RESULT(SOPC_ServerInternal_SetStoppingState());
        }

        SOPC_ServerInternal_SynchShutdown();
    }

    return status;
}

SOPC_ReturnStatus SOPC_ServerHelper_LocalServiceSync(void* request, void** response)
{
    if (NULL == request || NULL == response)
    {
        SOPC_ServerInternal_DeleteLocalRequest(request);
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ServerInternal_IsStarted())
    {
        SOPC_ServerInternal_DeleteLocalRequest(request);
        return SOPC_STATUS_INVALID_STATE;
    }
    // Allocate local service helper context
    SOPC_HelperConfigInternal_Ctx* ctx = SOPC_HelperConfigInternalCtx_Create(0, SE_LOCAL_SERVICE_RESPONSE);
    if (NULL == ctx)
    {
        SOPC_ServerInternal_DeleteLocalRequest(request);
        return SOPC_STATUS_OUT_OF_MEMORY;
    }
    // Store the context in the list of pending local service requests (to manage unanswered requests on clear)
    SOPC_Mutex_Lock(&sopc_server_helper_config.stateMutex);
    uintptr_t addedCtx =
        SOPC_SLinkedList_Append(sopc_server_helper_config.localServiceListReqCtxList, 0, (uintptr_t) ctx);
    SOPC_Mutex_Unlock(&sopc_server_helper_config.stateMutex);
    if ((SOPC_HelperConfigInternal_Ctx*) addedCtx != ctx)
    {
        SOPC_Free(ctx);
        SOPC_ServerInternal_DeleteLocalRequest(request);
        return SOPC_STATUS_OUT_OF_MEMORY;
    }

    bool sendResult = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    SOPC_Mutex_Lock(&sopc_server_helper_config.syncLocalServiceMutex);
    if (sopc_server_helper_config.syncCalled)
    {
        // Synchronous call already in execution
        status = SOPC_STATUS_INVALID_STATE;
    }
    else
    {
        sopc_server_helper_config.syncCalled = true;
        SOPC_ASSERT(NULL == sopc_server_helper_config.syncResp);
        // Set helper local service context
        ctx->eventCtx.localService.isSyncCall = true;
        ctx->eventCtx.localService.syncId = sopc_server_helper_config.syncLocalServiceId;
        ctx->eventCtx.localService.customAsyncRespCb = NULL;

        // Send request
        sendResult = SOPC_ToolkitServer_AsyncLocalServiceRequest(sopc_server_helper_config.endpointIndexes[0], request,
                                                                 (uintptr_t) ctx, false);
        status = sendResult ? SOPC_STATUS_OK : SOPC_STATUS_NOK;

        // Wait until response received or error status (timeout)
        while (SOPC_STATUS_OK == status && NULL == sopc_server_helper_config.syncResp)
        {
            status = SOPC_Mutex_UnlockAndTimedWaitCond(&sopc_server_helper_config.syncLocalServiceCond,
                                                       &sopc_server_helper_config.syncLocalServiceMutex,
                                                       SOPC_HELPER_LOCAL_RESPONSE_TIMEOUT_MS);
        }
        if (SOPC_STATUS_OK == status)
        {
            SOPC_ASSERT(NULL != sopc_server_helper_config.syncResp);
            // Set response output
            *response = sopc_server_helper_config.syncResp;
        }
        else if (sendResult && NULL != sopc_server_helper_config.syncResp)
        {
            // This is possible timeout occurred during response reception, in this case we might ignore timeout
            if (SOPC_STATUS_TIMEOUT == status)
            {
                // Set response output
                *response = sopc_server_helper_config.syncResp;
                status = SOPC_STATUS_OK;
            }
            else
            {
                // Clear response since result incorrect
                SOPC_EncodeableObject_Clear(*(SOPC_EncodeableType**) sopc_server_helper_config.syncResp,
                                            sopc_server_helper_config.syncResp);
            }
        }
        sopc_server_helper_config.syncResp = NULL;
        sopc_server_helper_config.syncCalled = false;
        sopc_server_helper_config.syncLocalServiceId++;
    }
    SOPC_Mutex_Unlock(&sopc_server_helper_config.syncLocalServiceMutex);

    // Degraded case: manage unsent message and context cleanup
    if (!sendResult)
    {
        SOPC_Mutex_Lock(&sopc_server_helper_config.stateMutex);
        SOPC_SLinkedList_RemoveFromValuePtr(sopc_server_helper_config.localServiceListReqCtxList, (uintptr_t) ctx);
        SOPC_Mutex_Unlock(&sopc_server_helper_config.stateMutex);
        SOPC_Free(ctx);
        SOPC_ServerInternal_DeleteLocalRequest(request);
        return SOPC_STATUS_INVALID_STATE;
    }
    return status;
}

SOPC_ReturnStatus SOPC_ServerHelper_LocalServiceAsyncCustom(SOPC_LocalServiceAsyncResp_Fct* asyncRespCb,
                                                            void* request,
                                                            uintptr_t userContext)
{
    return SOPC_ServerInternal_InternalLocalServiceAsync(asyncRespCb, request, userContext, false, NULL, false);
}

SOPC_ReturnStatus SOPC_ServerHelper_LocalServicePrioAsyncCustom(SOPC_LocalServiceAsyncResp_Fct* asyncRespCb,
                                                                void* request,
                                                                uintptr_t userContext)
{
    return SOPC_ServerInternal_InternalLocalServiceAsync(asyncRespCb, request, userContext, false, NULL, true);
}

SOPC_ReturnStatus SOPC_ServerHelper_LocalServiceAsync(void* request, uintptr_t userContext)
{
    return SOPC_ServerHelper_LocalServiceAsyncCustom(NULL, request, userContext);
}

SOPC_ReturnStatus SOPC_ServerHelper_CreateEvent(const SOPC_NodeId* eventTypeId, SOPC_Event** event)
{
    if (NULL == eventTypeId || NULL == event)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (!SOPC_ServerInternal_IsConfiguring() && !SOPC_ServerInternal_IsStarted())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
#if S2OPC_EVENT_MANAGEMENT
    SOPC_S2OPC_Config* pConfig = SOPC_CommonHelper_GetConfiguration();
    SOPC_ASSERT(NULL != pConfig);
    if (NULL == pConfig->serverConfig.eventTypes)
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    *event = SOPC_EventManager_CreateEventInstance(pConfig->serverConfig.eventTypes, eventTypeId);
    status = (NULL == *event ? SOPC_STATUS_INVALID_PARAMETERS : SOPC_STATUS_OK);
#else
    status = SOPC_STATUS_NOT_SUPPORTED;
#endif
    return status;
}

SOPC_ReturnStatus SOPC_ServerHelper_TriggerEvent(const SOPC_NodeId* notifierNodeId,
                                                 SOPC_Event* event,
                                                 SOPC_SessionId optSessionId,
                                                 uint32_t optSubscriptionId,
                                                 uint32_t optMonitoredItemId)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    if (NULL == notifierNodeId || NULL == event)
    {
        status = SOPC_STATUS_INVALID_PARAMETERS;
    }
    if (SOPC_STATUS_OK == status && !SOPC_ServerInternal_IsStarted())
    {
        status = SOPC_STATUS_INVALID_STATE;
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ToolkitServer_TriggerEvent(notifierNodeId, event, optSessionId, optSubscriptionId, optMonitoredItemId);
    }
    else
    {
        // Deallocate the event if it is not triggered
        SOPC_Event_Delete(&event);
    }

    return status;
}

SOPC_ReturnStatus SOPC_ServerHelper_CloseSessions(SOPC_SessionId exceptSessionId)
{
    if (!SOPC_ServerInternal_IsStarted())
    {
        return SOPC_STATUS_INVALID_STATE;
    }
    SOPC_ToolkitServer_AsyncCloseSessions(exceptSessionId, false);
    return SOPC_STATUS_OK;
}
