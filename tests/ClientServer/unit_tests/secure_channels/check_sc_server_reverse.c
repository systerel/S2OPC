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
 * \brief Server reverse connection timeouts in the secure channels layer (sockets and services stubbed).
 *
 * Checks that the server waits for Hello after ReverseHello during
 * ::SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS instead of ::SOPC_SC_CONNECTION_TIMEOUT_MS,
 * that ::SOPC_SC_CONNECTION_TIMEOUT_MS applies again from Hello reception,
 * and that a new reverse connection is attempted after expiry.
 *
 * The stub stubs/stub_sc_sopc_sockets_api.c replaces the sockets layer, so no network is used.
 * The tests simulate socket events and record the socket and services events produced by the layer.
 *
 *
 * The target is compiled with short timeouts (see CMakeLists.txt).
 * If you want to debug the exe, you should define env var CK_FORK=no
 */

#include <check.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h> /* EXIT_* */
#include <string.h>

#include "check_sc_rcv_helpers.h"
#include "event_helpers.h"
#include "opcua_statuscodes.h"
#include "sopc_common.h"
#include "sopc_crypto_profiles.h"
#include "sopc_encoder.h"
#include "sopc_macros.h"
#include "sopc_mem_alloc.h"
#include "sopc_protocol_constants.h"
#include "sopc_secure_channels_api.h"
#include "sopc_threads.h"
#include "sopc_time_reference.h"
#include "sopc_toolkit_config.h"
#include "sopc_toolkit_config_constants.h"
#include "sopc_user_app_itf.h"
#include "stub_sc_sopc_sockets_api.h"

/* Pause of the client after ReverseHello beyond SOPC_SC_CONNECTION_TIMEOUT_MS (test_pause_after_rhe_then_hello) */
#define PAUSE_EXTRA_MS 500
/* Minimum margin of the wait for Hello timeout over SOPC_SC_CONNECTION_TIMEOUT_MS
   to be able to detect different timeouts in this test */
#define WAIT_HELLO_MIN_EXTRA_MS 2000
/* Margin used to cover the delay between start time measurement and actual event treatment */
#define EARLY_MARGIN_MS 500
/* Maximum delay of the expiry event after the expected timeout */
#define EXPIRY_MAX_DELAY_MS 2000
/* Libcheck default (4 s) is lower than the longest scenarios */
#define TEST_CASE_TIMEOUT_S 30

/* Length of the TCP UA message type ("HEL", "ACK", "ERR", "RHE"), followed by the chunk type */
#define MSG_TYPE_LENGTH SOPC_UA_HEADER_ISFINAL_POSITION

/* Endpoint configuration: a single security configuration and a single client to connect */
#define NB_SECU_CONFIGS 1
#define NB_CLIENTS_TO_CONNECT 1

#if SOPC_SC_CONNECTION_TIMEOUT_MS + WAIT_HELLO_MIN_EXTRA_MS > SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS
#error "Test requires a wait for Hello timeout >= SOPC_SC_CONNECTION_TIMEOUT_MS + WAIT_HELLO_MIN_EXTRA_MS"
#endif
#if EARLY_MARGIN_MS >= SOPC_SC_CONNECTION_TIMEOUT_MS || EARLY_MARGIN_MS >= WAIT_HELLO_MIN_EXTRA_MS
#error "Test requires EARLY_MARGIN_MS < SOPC_SC_CONNECTION_TIMEOUT_MS and EARLY_MARGIN_MS < WAIT_HELLO_MIN_EXTRA_MS"
#endif

static char sEndpointUrl[] = "opc.tcp://localhost:8888/myEndPoint";
static char sClientUrl[] = "opc.tcp://localhost:4844";
static const char sServerUri[] = "urn:S2OPC:check_sc_server_reverse";

// Socket index simulated by the sockets stub
static const uint32_t socketIdx = 10;

// HEL message with endpoint URL sEndpointUrl
static char sHelloMsg[] =
    "48454c464300000000000000ffff0000ffff0000fbff040005000000230000006f70632e74637"
    "03a2f2f6c6f63616c686f73743a383838382f6d79456e64506f696e74";

static SOPC_Server_Config serverConfig;
static SOPC_Endpoint_Config epConfig;
static uint32_t epConfigIdx = 0;

/**
 * \brief Waits for the next socket event requested by the secure channels layer and checks its type.
 *
 * \param expEvent  Expected socket event type
 *
 * \return The socket event, never NULL: the caller frees it and its parameters
 */
static SOPC_LooperEvent* Wait_Socket_Event(const SOPC_Sockets_InputEvent expEvent)
{
    SOPC_LooperEvent* pSocketEvent = NULL;
    WaitEvent(socketsInputEvents, (void**) &pSocketEvent);
    ck_assert_ptr_nonnull(pSocketEvent);
    ck_assert_int_eq((int32_t) expEvent, pSocketEvent->event);
    return pSocketEvent;
}

/**
 * \brief Checks that the secure channels layer requested no socket event.
 */
static void Check_No_Socket_Event(void)
{
    SOPC_LooperEvent* pSocketEvent = NULL;
    SOPC_ReturnStatus status = SOPC_AsyncQueue_NonBlockingDequeue(socketsInputEvents, (void**) &pSocketEvent);
    if (SOPC_STATUS_OK == status)
    {
        printf("SC_Server_Reverse: unexpected socket event %" PRIi32 "\n", pSocketEvent->event);
    }
    ck_assert_int_eq(SOPC_STATUS_WOULD_BLOCK, status);
}

/**
 * \brief Checks a message written on the simulated socket: its type,
 *        and its TCP error code for an ERR message. Frees the event.
 *
 * \param pSocketEvent  Socket event of the message
 * \param pMsgType      Expected message type: "RHE", "ACK" or "ERR"
 * \param expErrorCode  Expected TCP error code of an ERR message, unused otherwise
 */
static void Check_Msg(SOPC_LooperEvent* const pSocketEvent,
                      const char* const pMsgType,
                      const SOPC_StatusCode expErrorCode)
{
    ck_assert_int_eq(SOCKET_WRITE, pSocketEvent->event);
    ck_assert_uint_eq(socketIdx, pSocketEvent->eltId);
    SOPC_Buffer* pBuffer = (SOPC_Buffer*) pSocketEvent->params;
    ck_assert_ptr_nonnull(pBuffer);
    ck_assert_uint_ge(pBuffer->length, SOPC_TCP_UA_HEADER_LENGTH);
    ck_assert_int_eq(0, memcmp(pBuffer->data, pMsgType, MSG_TYPE_LENGTH));
    if (0 == strcmp("ERR", pMsgType))
    {
        ck_assert_uint_ge(pBuffer->length, SOPC_TCP_UA_ERR_MIN_MSG_LENGTH);
        // TCP error code follows the header
        SOPC_StatusCode errorCode = 0;
        SOPC_ReturnStatus status = SOPC_Buffer_SetPosition(pBuffer, SOPC_TCP_UA_HEADER_LENGTH);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_UInt32_Read(&errorCode, pBuffer, 0);
        }
        ck_assert_int_eq(SOPC_STATUS_OK, status);
        ck_assert_uint_eq(expErrorCode, errorCode);
    }
    SOPC_Buffer_Delete(pBuffer);
    SOPC_Free(pSocketEvent);
}

/**
 * \brief Waits for a message written on the simulated socket and checks it (see Check_Msg).
 *
 * \param pMsgType      Expected message type: "RHE", "ACK" or "ERR"
 * \param expErrorCode  Expected TCP error code of an ERR message, unused otherwise
 */
static void Check_Written_Msg(const char* const pMsgType, const SOPC_StatusCode expErrorCode)
{
    Check_Msg(Wait_Socket_Event(SOCKET_WRITE), pMsgType, expErrorCode);
}

/**
 * \brief Waits for the reverse socket connection request to sClientUrl.
 *
 * \return The secure connection index of the request
 */
static uint32_t Wait_Reverse_Socket_Request(void)
{
    SOPC_LooperEvent* pSocketEvent = Wait_Socket_Event(SOCKET_CREATE_CONNECTION);
    ck_assert_ptr_nonnull((void*) pSocketEvent->params);
    ck_assert_str_eq(sClientUrl, (const char*) pSocketEvent->params);
    uint32_t scIdx = pSocketEvent->eltId;
    SOPC_Free((void*) pSocketEvent->params);
    SOPC_Free(pSocketEvent);
    return scIdx;
}

/**
 * \brief Simulates the reverse socket connection and checks that ReverseHello is sent.
 *
 * \param scIdx  Secure connection index of the reverse socket connection request
 */
static void Connect_Reverse_Socket(const uint32_t scIdx)
{
    SOPC_ReturnStatus status =
        SOPC_EventHandler_Post(socketsEventHandler, SOCKET_CREATED, scIdx, (uintptr_t) NULL, socketIdx);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    status = SOPC_EventHandler_Post(socketsEventHandler, SOCKET_CONNECTION, scIdx, (uintptr_t) NULL, socketIdx);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    Check_Written_Msg("RHE", 0);
}

/**
 * \brief Checks that the server closes the connection with ERR Bad_Timeout on the timeout expiry,
 *        and attempts a new reverse connection.
 *
 * \param startTime  Time taken before the event that starts the timeout
 * \param timeoutMs  Expected timeout
 */
static void Check_Timeout_Close_And_Retry(const SOPC_TimeReference startTime, const uint32_t timeoutMs)
{
    SOPC_LooperEvent* pSocketEvent = NULL;
    WaitEventTimeout(socketsInputEvents, (void**) &pSocketEvent, timeoutMs + EXPIRY_MAX_DELAY_MS);
    ck_assert_ptr_nonnull(pSocketEvent);
    ck_assert_uint_ge(SOPC_TimeReference_GetCurrent() - startTime, timeoutMs - EARLY_MARGIN_MS);
    Check_Msg(pSocketEvent, "ERR", OpcUa_BadTimeout);
    pSocketEvent = Wait_Socket_Event(SOCKET_CLOSE);
    ck_assert_uint_eq(socketIdx, pSocketEvent->eltId);
    SOPC_Free(pSocketEvent);
    // New reverse connection after SOPC_REVERSE_CONNECTION_RETRY_DELAY_MS:
    // only the request is checked, its connection index is not used
    SOPC_UNUSED_RESULT(Wait_Reverse_Socket_Request());
}

/**
 * \brief Test fixture: initializes the toolkit, configures an endpoint with a reverse connection to sClientUrl
 *        and opens it.
 */
static void Setup_Server_Reverse(void)
{
    SOPC_Log_Configuration logConfiguration = SOPC_Common_GetDefaultLogConfiguration();
    logConfiguration.logSysConfig.fileSystemLogConfig.logDirPath = "./check_sc_server_reverse_logs/";
    logConfiguration.logLevel = SOPC_LOG_LEVEL_DEBUG;
    SOPC_ReturnStatus status = SOPC_Common_Initialize(&logConfiguration, NULL);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    status = SOPC_Toolkit_Initialize(NULL);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    Check_SC_Init();

    memset(&serverConfig, 0, sizeof(serverConfig));
    status = SOPC_String_AttachFromCstring(&serverConfig.serverDescription.ApplicationUri, sServerUri);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    // Endpoint without listener and with 1 reverse connection to a client
    memset(&epConfig, 0, sizeof(epConfig));
    epConfig.serverConfigPtr = &serverConfig;
    epConfig.endpointURL = sEndpointUrl;
    epConfig.nbSecuConfigs = NB_SECU_CONFIGS;
    status =
        SOPC_String_AttachFromCstring(&epConfig.secuConfigurations[0].securityPolicy, SOPC_SecurityPolicy_None_URI);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    epConfig.secuConfigurations[0].securityModes = SOPC_SECURITY_MODE_NONE_MASK;
    epConfig.noListening = true;
    epConfig.nbClientsToConnect = NB_CLIENTS_TO_CONNECT;
    epConfig.clientsToConnect[0].clientEndpointURL = sClientUrl;

    epConfigIdx = SOPC_ToolkitServer_AddEndpointConfig(&epConfig);
    ck_assert_uint_ne(0, epConfigIdx);
    status = SOPC_ToolkitServer_Configured();
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    // Notify SC layer that server configuration is locked (done by services layer in toolkit)
    status = SOPC_SecureChannels_EnqueueEvent(SE_TO_SCS_SERVER_CONFIGURED, 0, (uintptr_t) true, 0);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    status = SOPC_SecureChannels_EnqueueEvent(EP_OPEN, epConfigIdx, (uintptr_t) NULL, 0);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
}

/**
 * \brief Test fixture: closes the endpoint and waits for the end of its closure before clearing the toolkit.
 */
static void Clear_Server_Reverse(void)
{
    SOPC_ReturnStatus status = SOPC_SecureChannels_EnqueueEvent(EP_CLOSE, epConfigIdx, (uintptr_t) NULL, 0);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    SOPC_LooperEvent* pEvent = NULL;
    WaitEvent(servicesEvents->events, (void**) &pEvent);
    ck_assert_ptr_nonnull(pEvent);
    ck_assert_int_eq(EP_CLOSED, pEvent->event);
    ck_assert_uint_eq(epConfigIdx, pEvent->eltId);
    SOPC_Free(pEvent);
    // Each test ends with a pending reverse connection request (Check_Timeout_Close_And_Retry):
    // EP_CLOSE requests its closure as next event, so it is closed after the EP_CLOSED notification
    pEvent = Wait_Socket_Event(SOCKET_CLOSE);
    SOPC_Free(pEvent);
    Check_No_Socket_Event();

    SOPC_Toolkit_Clear();
    Check_SC_Clear();
}

/* Client pauses after ReverseHello longer than SOPC_SC_CONNECTION_TIMEOUT_MS, then sends Hello:
 * no ERR during the pause, then SOPC_SC_CONNECTION_TIMEOUT_MS bounds the establishment again. */
START_TEST(test_pause_after_rhe_then_hello)
{
    uint32_t scIdx = Wait_Reverse_Socket_Request();
    Connect_Reverse_Socket(scIdx);

    // Pause of the client: no event to wait for
    SOPC_Sleep(SOPC_SC_CONNECTION_TIMEOUT_MS + PAUSE_EXTRA_MS);
    Check_No_Socket_Event();

    const SOPC_TimeReference helloTime = SOPC_TimeReference_GetCurrent();
    SOPC_ReturnStatus status = Simulate_Received_Message(scIdx, sHelloMsg);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    Check_Written_Msg("ACK", 0);

    // No OPN: establishment timer (restarted on Hello) expires before wait for Hello timer would have
    Check_Timeout_Close_And_Retry(helloTime, SOPC_SC_CONNECTION_TIMEOUT_MS);
}
END_TEST

/* Client never sends Hello:
 * - ERR Bad_Timeout after SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS, not after SOPC_SC_CONNECTION_TIMEOUT_MS
 * - then a new reverse connection is attempted. */
START_TEST(test_wait_hello_timeout)
{
    uint32_t scIdx = Wait_Reverse_Socket_Request();
    const SOPC_TimeReference connectionTime = SOPC_TimeReference_GetCurrent();
    Connect_Reverse_Socket(scIdx);

    Check_Timeout_Close_And_Retry(connectionTime, SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS);
}
END_TEST

static Suite* tests_make_suite_server_reverse(void)
{
    Suite* s = suite_create("SC layer: server reverse connection timeouts");
    TCase* tc = tcase_create("Wait for Hello after ReverseHello");
    tcase_add_checked_fixture(tc, Setup_Server_Reverse, Clear_Server_Reverse);
    tcase_set_timeout(tc, TEST_CASE_TIMEOUT_S);
    tcase_add_test(tc, test_pause_after_rhe_then_hello);
    tcase_add_test(tc, test_wait_hello_timeout);
    suite_add_tcase(s, tc);
    return s;
}

int main(void)
{
    SRunner* sr = srunner_create(tests_make_suite_server_reverse());
    srunner_run_all(sr, CK_NORMAL);
    int numberFailed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (0 == numberFailed) ? EXIT_SUCCESS : EXIT_FAILURE;
}
