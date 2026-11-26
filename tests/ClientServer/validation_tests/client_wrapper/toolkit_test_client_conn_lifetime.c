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
 * The test uses an embedded server and the client wrapper internal API.
 * The test intercepts the client toolkit events (::SOPC_CommonHelper_SetClientComEvent)
 * to hold a response back and inject it later as a failure event.
 * The test stops the server to trigger the connection callback (Disconnected event).
 * During the callback, the main thread disconnects the connection,
 * the callback disconnects it, or another thread clears the client.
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
// Delay during which the client clear must remain blocked by the connection callback in progress
#define CLEAR_BLOCKED_CHECK_MS 500

#define TEST_PREFIX "<Test_Client_Conn_Lifetime"

static int32_t serverStopped = 0;

// Interception of the next session response: set by the test, reset when the response is held
static int32_t holdNextResponse = 0;
static void* heldResponseContext = NULL;

// Asynchronous response callback calls (response or failure)
static int32_t asyncRespCount = 0;
static int32_t asyncRespFailureCount = 0;

// Action of the connection callback on the next Disconnected event
typedef enum
{
    DISCONNECTED_ACTION_NONE = 0,
    DISCONNECTED_ACTION_BLOCK_THEN_DISCONNECT, // waits for callbackRelease, then disconnects the connection
    DISCONNECTED_ACTION_DISCONNECT,            // disconnects the connection
} DisconnectedAction;

#define CALLBACK_MAX_BLOCKING_MS 10000

static int32_t disconnectedAction = DISCONNECTED_ACTION_NONE;
static int32_t callbackBlocked = 0;
static int32_t callbackRelease = 0;
static int32_t callbackDone = 0;
static int32_t callbackDisconnectStatus = SOPC_STATUS_NOK;

static int32_t clientCleared = 0;
static int32_t callbackDoneOnClear = 0;

static void SOPC_ServerStoppedCallback(SOPC_ReturnStatus status)
{
    SOPC_UNUSED_ARG(status);
    SOPC_Atomic_Int_Set(&serverStopped, 1);
}

static void SOPC_ClientConnectionEventCb(SOPC_ClientConnection* conn,
                                         SOPC_ClientConnectionEvent event,
                                         SOPC_StatusCode status)
{
    SOPC_UNUSED_ARG(status);
    const int32_t action = SOPC_Atomic_Int_Get(&disconnectedAction);
    if (SOPC_ClientConnectionEvent_Disconnected != event || DISCONNECTED_ACTION_NONE == action)
    {
        return;
    }
    SOPC_Atomic_Int_Set(&disconnectedAction, DISCONNECTED_ACTION_NONE);
    if (DISCONNECTED_ACTION_BLOCK_THEN_DISCONNECT == action)
    {
        SOPC_Atomic_Int_Set(&callbackBlocked, 1);
        for (uint32_t waitedMs = 0; 0 == SOPC_Atomic_Int_Get(&callbackRelease) && waitedMs < CALLBACK_MAX_BLOCKING_MS;
             waitedMs += SLEEP_TIMEOUT_MS)
        {
            SOPC_Sleep(SLEEP_TIMEOUT_MS);
        }
    }
    // The connection is still allocated during the callback, even if disconnected meanwhile
    SOPC_ClientConnection* connCopy = conn;
    SOPC_Atomic_Int_Set(&callbackDisconnectStatus, (int32_t) SOPC_ClientHelper_Disconnect(&connCopy));
    SOPC_Atomic_Int_Set(&callbackDone, 1);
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

// context is an int32_t* flag
static bool is_flag_set(void* context)
{
    return 0 != SOPC_Atomic_Int_Get((int32_t*) context);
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
 * Before the fix #1851, the disconnection freed the request context, so this late event caused a use after free. */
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

static SOPC_ReturnStatus start_server(void)
{
    SOPC_Atomic_Int_Set(&serverStopped, 0);
    return SOPC_ServerHelper_StartServer(SOPC_ServerStoppedCallback);
}

// Connects then requests the given action from the connection callback on the Disconnected event
static SOPC_ReturnStatus connect_with_action(SOPC_SecureConnection_Config* secureConnConfig,
                                             DisconnectedAction action,
                                             SOPC_ClientConnection** connection)
{
    SOPC_Atomic_Int_Set(&callbackBlocked, 0);
    SOPC_Atomic_Int_Set(&callbackRelease, 0);
    SOPC_Atomic_Int_Set(&callbackDone, 0);
    SOPC_Atomic_Int_Set(&callbackDisconnectStatus, SOPC_STATUS_NOK);
    SOPC_ReturnStatus status = SOPC_ClientHelper_Connect(secureConnConfig, SOPC_ClientConnectionEventCb, connection);
    if (SOPC_STATUS_OK == status)
    {
        SOPC_Atomic_Int_Set(&disconnectedAction, (int32_t) action);
    }
    return status;
}

/* The connection callback is blocked on the Disconnected event (server stopped)
 * and meanwhile the main thread disconnects the connection.
 * The disconnection succeeds without waiting because the connection is in error.
 * Once released, the callback can still use the connection, so its disconnection fails with INVALID_STATE.
 * Before the fix #1851, the main thread freed the connection, so the callback caused a use after free. */
static SOPC_ReturnStatus check_disconnection_during_callback(SOPC_SecureConnection_Config* secureConnConfig)
{
    SOPC_ClientConnection* connection = NULL;
    SOPC_ReturnStatus status =
        connect_with_action(secureConnConfig, DISCONNECTED_ACTION_BLOCK_THEN_DISCONNECT, &connection);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_StopServer();
    }
    if (SOPC_STATUS_OK == status && !wait_for(is_flag_set, &callbackBlocked))
    {
        status = SOPC_STATUS_TIMEOUT;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ClientHelper_Disconnect(&connection);
    }
    SOPC_Atomic_Int_Set(&callbackRelease, 1);
    if (SOPC_STATUS_OK == status)
    {
        status = wait_for(is_flag_set, &callbackDone) ? SOPC_STATUS_OK : SOPC_STATUS_TIMEOUT;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = (SOPC_STATUS_INVALID_STATE == SOPC_Atomic_Int_Get(&callbackDisconnectStatus)) ? SOPC_STATUS_OK
                                                                                               : SOPC_STATUS_NOK;
    }
    if (SOPC_STATUS_OK == status && !wait_for(is_server_stopped, NULL))
    {
        status = SOPC_STATUS_TIMEOUT;
    }
    print_result("disconnection during the connection callback", status);
    if (SOPC_STATUS_OK == status)
    {
        status = start_server();
    }
    return status;
}

/* The connection callback disconnects the connection on the Disconnected event (server stopped).
 * The disconnection succeeds without deadlock and the event treatment frees the connection at its end.
 * A new connection with the same configuration succeeds once the server is restarted. */
static SOPC_ReturnStatus check_disconnection_from_callback(SOPC_SecureConnection_Config* secureConnConfig)
{
    SOPC_ClientConnection* connection = NULL;
    SOPC_ReturnStatus status = connect_with_action(secureConnConfig, DISCONNECTED_ACTION_DISCONNECT, &connection);
    if (SOPC_STATUS_OK == status)
    {
        status = stop_server();
    }
    if (SOPC_STATUS_OK == status)
    {
        status = wait_for(is_flag_set, &callbackDone) ? SOPC_STATUS_OK : SOPC_STATUS_TIMEOUT;
    }
    if (SOPC_STATUS_OK == status)
    {
        // Disconnected by the callback
        connection = NULL;
        status = (SOPC_STATUS_OK == SOPC_Atomic_Int_Get(&callbackDisconnectStatus)) ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = start_server();
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ClientHelper_Connect(secureConnConfig, SOPC_ClientConnectionEventCb, &connection);
    }
    if (NULL != connection)
    {
        SOPC_ReturnStatus discoStatus = SOPC_ClientHelper_Disconnect(&connection);
        status = (SOPC_STATUS_OK == status) ? discoStatus : status;
    }
    print_result("disconnection from the connection callback", status);
    return status;
}

static void* client_clear_thread(void* arg)
{
    SOPC_UNUSED_ARG(arg);
    SOPC_ClientConfigHelper_Clear();
    // The connection callback in progress must be done once the client clear returns
    SOPC_Atomic_Int_Set(&callbackDoneOnClear, SOPC_Atomic_Int_Get(&callbackDone));
    SOPC_Atomic_Int_Set(&clientCleared, 1);
    return NULL;
}

/* The connection callback is blocked on the Disconnected event (server stopped)
 * and meanwhile another thread clears the client.
 * The clear waits for the end of the callback,
 * so the callback can still use the connection and its disconnection fails with INVALID_STATE.
 * Before the fix #1851, the clear freed the connection and the client configuration during the callback.
 * This test is the last client test because it clears the client. */
static SOPC_ReturnStatus check_client_clear_during_callback(SOPC_SecureConnection_Config* secureConnConfig)
{
    SOPC_ClientConnection* connection = NULL;
    SOPC_Thread clearThread;
    bool threadCreated = false;
    SOPC_ReturnStatus status =
        connect_with_action(secureConnConfig, DISCONNECTED_ACTION_BLOCK_THEN_DISCONNECT, &connection);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_StopServer();
    }
    if (SOPC_STATUS_OK == status && !wait_for(is_flag_set, &callbackBlocked))
    {
        status = SOPC_STATUS_TIMEOUT;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Thread_Create(&clearThread, client_clear_thread, NULL, "ClientClear");
        threadCreated = (SOPC_STATUS_OK == status);
    }
    if (SOPC_STATUS_OK == status)
    {
        SOPC_Sleep(CLEAR_BLOCKED_CHECK_MS);
        status = (0 == SOPC_Atomic_Int_Get(&clientCleared)) ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
    }
    SOPC_Atomic_Int_Set(&callbackRelease, 1);
    if (threadCreated)
    {
        SOPC_ReturnStatus joinStatus = SOPC_Thread_Join(&clearThread);
        status = (SOPC_STATUS_OK == status) ? joinStatus : status;
    }
    if (SOPC_STATUS_OK == status)
    {
        status = (1 == SOPC_Atomic_Int_Get(&callbackDoneOnClear) &&
                  SOPC_STATUS_INVALID_STATE == SOPC_Atomic_Int_Get(&callbackDisconnectStatus))
                     ? SOPC_STATUS_OK
                     : SOPC_STATUS_NOK;
    }
    if (SOPC_STATUS_OK == status && !wait_for(is_server_stopped, NULL))
    {
        status = SOPC_STATUS_TIMEOUT;
    }
    print_result("client clear during the connection callback", status);
    if (SOPC_STATUS_OK == status)
    {
        status = start_server();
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
        status = start_server();
    }
    if (SOPC_STATUS_OK == status)
    {
        status = check_late_event_after_disconnection(secureConnConfig);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = check_disconnection_during_callback(secureConnConfig);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = check_disconnection_from_callback(secureConnConfig);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = check_client_clear_during_callback(secureConnConfig);
    }

    SOPC_ReturnStatus stopStatus = stop_server();

    // No effect if already cleared by the last test
    SOPC_ClientConfigHelper_Clear();
    SOPC_ServerConfigHelper_Clear();
    SOPC_CommonHelper_Clear();

    const bool ok = SOPC_STATUS_OK == status && SOPC_STATUS_OK == stopStatus;
    printf("%s: final result: %s\n", TEST_PREFIX, ok ? "OK" : "NOK");
    return ok ? 0 : 1;
}
