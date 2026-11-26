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

/** \file
 *
 * \brief Client wrapper lifetime of the connection and request contexts against late or concurrent toolkit events.
 *
 * The test uses an embedded server and the client wrapper internal API: the client toolkit events are intercepted
 * (::SOPC_CommonHelper_SetClientComEvent) to hold a response back and inject it later as a failure event.
 */

#include <stdio.h>

#include "sopc_atomic.h"
#include "sopc_common.h"
#include "sopc_encodeabletype.h"
#include "sopc_macros.h"
#include "sopc_threads.h"

#include "libs2opc_client.h"
#include "libs2opc_client_config.h"
#include "libs2opc_client_config_custom.h"
#include "libs2opc_client_internal.h"
#include "libs2opc_common_config.h"
#include "libs2opc_common_internal.h"
#include "libs2opc_request_builder.h"
#include "libs2opc_server.h"
#include "libs2opc_server_config.h"
#include "libs2opc_server_config_custom.h"

#include "embedded/sopc_addspace_loader.h"

#define DEFAULT_ENDPOINT_URL "opc.tcp://localhost:4841"
#define DEFAULT_APPLICATION_URI "urn:S2OPC:localhost"
#define DEFAULT_PRODUCT_URI "urn:S2OPC:localhost:product"
#define CLIENT_APPLICATION_URI "urn:S2OPC:localhost:client"

#define SLEEP_TIMEOUT_MS 50
#define WAIT_TIMEOUT_MS 5000

#define TEST_PREFIX "<Test_Client_Conn_Lifetime"

static int32_t serverStopped = 0;

// Interception of the next session response: set by the test, reset when the response is held
static int32_t holdNextResponse = 0;
static void* heldResponseContext = NULL;

// Asynchronous response callback calls (response or failure)
static int32_t asyncRespCount = 0;
static int32_t asyncRespFailureCount = 0;

static void SOPC_ServerStoppedCallback(SOPC_ReturnStatus status)
{
    SOPC_UNUSED_ARG(status);
    SOPC_Atomic_Int_Set(&serverStopped, 1);
}

static void SOPC_ClientConnectionEventCb(SOPC_ClientConnection* config,
                                         SOPC_ClientConnectionEvent event,
                                         SOPC_StatusCode status)
{
    SOPC_UNUSED_ARG(config);
    SOPC_UNUSED_ARG(event);
    SOPC_UNUSED_ARG(status);
}

static void SOPC_ClientAsyncRespCb(SOPC_EncodeableType* type, const void* response, uintptr_t userContext)
{
    SOPC_UNUSED_ARG(type);
    SOPC_UNUSED_ARG(userContext);
    SOPC_Atomic_Int_Add(&asyncRespCount, 1);
    if (NULL == response)
    {
        SOPC_Atomic_Int_Add(&asyncRespFailureCount, 1);
    }
}

/* Intercepts the client toolkit events (Application thread). If requested, holds the next session response back.
 * The toolkit frees the response on return. */
static void SOPC_ClientComEventInterceptor(SOPC_App_Com_Event event,
                                           uint32_t IdOrStatus,
                                           void* param,
                                           uintptr_t appContext)
{
    if (SE_RCV_SESSION_RESPONSE == event && 0 != SOPC_Atomic_Int_Get(&holdNextResponse))
    {
        SOPC_Atomic_Int_Set(&holdNextResponse, 0);
        SOPC_Atomic_Ptr_Set(&heldResponseContext, (void*) appContext);
    }
    else
    {
        SOPC_ClientInternal_ToolkitEventCallback(event, IdOrStatus, param, appContext);
    }
}

// Condition evaluated periodically by wait_for
typedef bool WaitCondition_Fct(void* context);

// Waits until the condition is true with a maximum duration of WAIT_TIMEOUT_MS. If the timeout expires, returns false
static bool wait_for(WaitCondition_Fct* condition, void* context)
{
    for (uint32_t waitedMs = 0; waitedMs <= WAIT_TIMEOUT_MS; waitedMs += SLEEP_TIMEOUT_MS)
    {
        if (condition(context))
        {
            return true;
        }
        SOPC_Sleep(SLEEP_TIMEOUT_MS);
    }
    return false;
}

static bool is_server_stopped(void* context)
{
    SOPC_UNUSED_ARG(context);
    return 0 != SOPC_Atomic_Int_Get(&serverStopped);
}

static bool is_response_held(void* context)
{
    SOPC_UNUSED_ARG(context);
    return NULL != SOPC_Atomic_Ptr_Get(&heldResponseContext);
}

static void print_result(const char* description, SOPC_ReturnStatus status)
{
    printf("%s: %s: %s\n", TEST_PREFIX, description, SOPC_STATUS_OK == status ? "OK" : "NOK");
}

static SOPC_ReturnStatus configure_server(void)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_Endpoint_Config* ep = SOPC_ServerConfigHelper_CreateEndpoint(DEFAULT_ENDPOINT_URL, true);
    // An unsecured endpoint (no certificate nor PKI needed) is sufficient for the test
    SOPC_SecurityPolicy* sp = (NULL == ep) ? NULL : SOPC_EndpointConfig_AddSecurityConfig(ep, SOPC_SecurityPolicy_None);
    if (NULL == sp)
    {
        status = SOPC_STATUS_OUT_OF_MEMORY;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_SecurityConfig_SetSecurityModes(sp, SOPC_SecurityModeMask_None);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_SecurityConfig_AddUserTokenPolicy(sp, &SOPC_UserTokenPolicy_Anonymous);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetApplicationDescription(DEFAULT_APPLICATION_URI, DEFAULT_PRODUCT_URI,
                                                                   "S2OPC client connection lifetime test server", NULL,
                                                                   OpcUa_ApplicationType_Server);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetShutdownCountdown(0);
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_AddressSpace* addressSpace = SOPC_Embedded_AddressSpace_LoadWithAlloc(true);
        status = (NULL != addressSpace) ? SOPC_ServerConfigHelper_SetAddressSpace(addressSpace) : SOPC_STATUS_NOK;
    }
    print_result("server configuration", status);
    return status;
}

static SOPC_ReturnStatus configure_client(SOPC_SecureConnection_Config** secureConnConfig)
{
    SOPC_ReturnStatus status = SOPC_ClientConfigHelper_SetApplicationDescription(
        CLIENT_APPLICATION_URI, CLIENT_APPLICATION_URI, "S2OPC client connection lifetime test client", NULL,
        OpcUa_ApplicationType_Client);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ClientConfigHelper_SetServiceAsyncResponse(SOPC_ClientAsyncRespCb);
    }
    if (SOPC_STATUS_OK == status)
    {
        *secureConnConfig = SOPC_ClientConfigHelper_CreateSecureConnection(
            "1", DEFAULT_ENDPOINT_URL, OpcUa_MessageSecurityMode_None, SOPC_SecurityPolicy_None);
        status = (NULL == *secureConnConfig) ? SOPC_STATUS_NOK : SOPC_STATUS_OK;
    }
    // Intercept the client toolkit events (set on client wrapper initialization)
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_CommonHelper_SetClientComEvent(SOPC_ClientComEventInterceptor);
    }
    print_result("client configuration", status);
    return status;
}

// Sends an asynchronous Read request of the server status
static SOPC_ReturnStatus send_async_read(SOPC_ClientConnection* connection)
{
    OpcUa_ReadRequest* readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ReturnStatus status = (NULL == readReq) ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK;
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ReadRequest_SetReadValueFromStrings(readReq, 0, "i=2256", SOPC_AttributeId_Value, NULL);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ClientHelper_ServiceAsync(connection, readReq, 0);
        readReq = NULL; // freed by client wrapper
    }
    if (NULL != readReq)
    {
        SOPC_EncodeableObject_Delete(&OpcUa_ReadRequest_EncodeableType, (void**) &readReq);
    }
    return status;
}

/* A request is pending in the state machine on disconnection because its response is held back,
 * so the disconnection completes the request with a failure.
 * The late failure event of the request must be ignored.
 * Before the fix, the disconnection freed the request context, so this late event caused a use after free. */
static SOPC_ReturnStatus check_late_event_after_disconnection(SOPC_SecureConnection_Config* secureConnConfig)
{
    SOPC_ClientConnection* connection = NULL;
    SOPC_ReturnStatus status = SOPC_ClientHelper_Connect(secureConnConfig, SOPC_ClientConnectionEventCb, &connection);
    if (SOPC_STATUS_OK == status)
    {
        SOPC_Atomic_Int_Set(&holdNextResponse, 1);
        status = send_async_read(connection);
    }
    if (SOPC_STATUS_OK == status && !wait_for(is_response_held, NULL))
    {
        status = SOPC_STATUS_TIMEOUT;
    }
    if (NULL != connection)
    {
        SOPC_ReturnStatus discoStatus = SOPC_ClientHelper_Disconnect(&connection);
        status = (SOPC_STATUS_OK == status) ? discoStatus : status;
    }
    // Pending request completed with a failure on disconnection
    if (SOPC_STATUS_OK == status &&
        (1 != SOPC_Atomic_Int_Get(&asyncRespCount) || 1 != SOPC_Atomic_Int_Get(&asyncRespFailureCount)))
    {
        status = SOPC_STATUS_NOK;
    }
    // Late failure event of the request: ignored
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ClientInternal_ToolkitEventCallback(SE_SND_REQUEST_FAILED, SOPC_STATUS_CLOSED, NULL,
                                                 (uintptr_t) SOPC_Atomic_Ptr_Get(&heldResponseContext));
        status = (1 == SOPC_Atomic_Int_Get(&asyncRespCount)) ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
    }
    print_result("late request event after disconnection ignored", status);
    return status;
}

static SOPC_ReturnStatus stop_server(void)
{
    SOPC_ReturnStatus status = SOPC_ServerHelper_StopServer();
    if (SOPC_STATUS_OK == status && !wait_for(is_server_stopped, NULL))
    {
        status = SOPC_STATUS_TIMEOUT;
    }
    return status;
}

int main(int argc, char* argv[])
{
    SOPC_UNUSED_ARG(argc);
    SOPC_UNUSED_ARG(argv);

    SOPC_SecureConnection_Config* secureConnConfig = NULL;

    SOPC_Log_Configuration logConfiguration = SOPC_Common_GetDefaultLogConfiguration();
    logConfiguration.logSysConfig.fileSystemLogConfig.logDirPath = "./toolkit_test_client_conn_lifetime_logs/";
    logConfiguration.logLevel = SOPC_LOG_LEVEL_DEBUG;
    SOPC_ReturnStatus status = SOPC_CommonHelper_Initialize(&logConfiguration, NULL);

    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_Initialize();
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ClientConfigHelper_Initialize();
    }
    if (SOPC_STATUS_OK == status)
    {
        status = configure_server();
    }
    if (SOPC_STATUS_OK == status)
    {
        status = configure_client(&secureConnConfig);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_StartServer(SOPC_ServerStoppedCallback);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = check_late_event_after_disconnection(secureConnConfig);
    }

    SOPC_ReturnStatus stopStatus = stop_server();

    SOPC_ClientConfigHelper_Clear();
    SOPC_ServerConfigHelper_Clear();
    SOPC_CommonHelper_Clear();

    const bool ok = SOPC_STATUS_OK == status && SOPC_STATUS_OK == stopStatus;
    printf("%s: final result: %s\n", TEST_PREFIX, ok ? "OK" : "NOK");
    return ok ? 0 : 1;
}
