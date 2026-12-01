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
 * \brief Client reverse connection establishment timeout in the secure channels layer (sockets and services stubbed).
 *
 * Checks that ::SOPC_SC_CONNECTION_TIMEOUT_MS applies again from the ReverseHello reception,
 * and that the timer started on the reverse connection request does not close a new connection
 * which reuses the released waiting connection index.
 *
 * tests/ClientServer/CMakeLists.txt defines for this target only:
 * - SOPC_SC_CONNECTION_TIMEOUT_MS=2000: short test duration;
 * - SOPC_MAX_SECURE_CONNECTIONS=4 (5 connection indexes): the connection indexes are allocated circularly,
 *   so the reused index test allocates all the free indexes to reuse the waiting connection index;
 * - SOPC_MAX_SESSIONS=1: required by the check SOPC_MAX_SECURE_CONNECTIONS > SOPC_MAX_SESSIONS (sessions unused).
 *
 * The stub stubs/stub_sc_sopc_sockets_api.c replaces the sockets layer, so no network is used.
 * The tests simulate socket events and record the socket and services events produced by the layer.
 *
 * If you want to debug the exe, you should define env var CK_FORK=no
 */

#include <check.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdlib.h> /* EXIT_* */
#include <string.h>

#include "check_sc_rcv_helpers.h"
#include "event_helpers.h"
#include "sopc_common.h"
#include "sopc_crypto_profiles.h"
#include "sopc_helper_string.h"
#include "sopc_mem_alloc.h"
#include "sopc_protocol_constants.h"
#include "sopc_secure_channels_api.h"
#include "sopc_threads.h"
#include "sopc_time_reference.h"
#include "sopc_toolkit_config.h"
#include "sopc_toolkit_config_constants.h"
#include "sopc_user_app_itf.h"
#include "stub_sc_sopc_sockets_api.h"

/* The reused index test allocates all the free secure connections: keep their number low */
#define MAX_TEST_CONNECTION_INDEXES 8
#if SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED > MAX_TEST_CONNECTION_INDEXES
#error "check_sc_client_reverse requires a reduced SOPC_MAX_SECURE_CONNECTIONS (see CMakeLists.txt)"
#endif

/* Margin used to cover the delay between start time measurement and actual event treatment */
#define EARLY_MARGIN_MS 500
/* Maximum delay of the expiry event after the expected timeout */
#define EXPIRY_MAX_DELAY_MS 2000
/* Delay between the reverse connection request and the ReverseHello reception.
 * The timer started on the request would expire SOPC_SC_CONNECTION_TIMEOUT_MS - RHE_DELAY_MS after the
 * ReverseHello before #1858 fix and SOPC_SC_CONNECTION_TIMEOUT_MS after the fix. */
#define RHE_DELAY_MS 1000
/* Delay between the reverse connection request and the reuse of the waiting connection index,
 * with the same constraints as RHE_DELAY_MS */
#define REUSE_DELAY_MS 1000

#if EARLY_MARGIN_MS >= RHE_DELAY_MS || RHE_DELAY_MS >= SOPC_SC_CONNECTION_TIMEOUT_MS
#error "Test requires EARLY_MARGIN_MS < RHE_DELAY_MS < SOPC_SC_CONNECTION_TIMEOUT_MS"
#endif
#if EARLY_MARGIN_MS >= REUSE_DELAY_MS || REUSE_DELAY_MS >= SOPC_SC_CONNECTION_TIMEOUT_MS
#error "Test requires EARLY_MARGIN_MS < REUSE_DELAY_MS < SOPC_SC_CONNECTION_TIMEOUT_MS"
#endif

/* Libcheck default (4 s) is lower than the longest scenarios */
#define TEST_CASE_TIMEOUT_S 30

/* Connection indexes are in [FIRST_CONNECTION_IDX, SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED] */
#define FIRST_CONNECTION_IDX 1
/* Connection index used by a reverse connection after ReverseHello: the token connection index */
#define NB_REVERSE_CONNECTION_INDEXES 1
/* Requested lifetime of the secure channel token (never reached by the tests) */
#define REQUESTED_LIFETIME_MS 100000

/* Length of the TCP UA message type ("HEL"), followed by the chunk type */
#define MSG_TYPE_LENGTH SOPC_UA_HEADER_ISFINAL_POSITION

/* Socket indexes simulated by the sockets stub, disjoint from the connection indexes */
#define LISTENER_SOCKET_IDX 900
#define FIRST_SOCKET_IDX 1000

static char sEndpointUrl[] = "opc.tcp://localhost:8888/myEndPoint";
static char sReverseEndpointUrl[] = "opc.tcp://localhost:4843";
static char sPeerInfo[] = "127.0.0.1:50000-";

// RHE message with server URI "urn:S2OPC:check_sc_client_reverse:server" and endpoint URL sEndpointUrl
static char sReverseHelloMsg[] =
    "524845465b0000002800000075726e3a53324f50433a636865636b5f73635f636c69656e745f"
    "726576657273653a736572766572230000006f70632e7463703a2f2f6c6f63616c686f73743a"
    "383838382f6d79456e64506f696e74";

static SOPC_SecureChannel_Config scConfig;
static SOPC_Client_Config clientConfig;
static uint32_t scConfigIdx = 0;
static uint32_t reverseEpConfigIdx = 0;
static uint32_t nextSocketIdx = FIRST_SOCKET_IDX;

/**
 * \brief Frees an event dequeued from a stub queue and the parameters that it owns.
 *
 * \param pEvent  Event to free
 */
static void Free_Event(SOPC_LooperEvent* pEvent)
{
    if (SOCKET_WRITE == pEvent->event)
    {
        SOPC_Buffer_Delete((SOPC_Buffer*) pEvent->params);
    }
    else if (SOCKET_CREATE_CONNECTION == pEvent->event || SOCKET_CREATE_LISTENER == pEvent->event)
    {
        SOPC_Free((void*) pEvent->params);
    }
    SOPC_Free(pEvent);
}

/**
 * \brief Waits for the next event of a stub queue and checks its type and element index.
 *
 * \param pQueue    Stub queue: socketsInputEvents or servicesEvents->events
 * \param expEvent  Expected event type
 * \param eltId     Expected element index
 *
 * \return The event, never NULL: the caller frees it with Free_Event
 */
static SOPC_LooperEvent* Wait_Event(SOPC_AsyncQueue* const pQueue, const int32_t expEvent, const uint32_t eltId)
{
    SOPC_LooperEvent* pEvent = NULL;
    WaitEvent(pQueue, (void**) &pEvent);
    ck_assert_ptr_nonnull(pEvent);
    ck_assert_int_eq(expEvent, pEvent->event);
    ck_assert_uint_eq(eltId, pEvent->eltId);
    return pEvent;
}

/**
 * \brief Waits for the socket closure on a connection timeout expiry, and checks that it does not occur
 *        more than EARLY_MARGIN_MS before SOPC_SC_CONNECTION_TIMEOUT_MS after startTime.
 *
 * \param startTime  Time taken before the event that starts the timeout
 *
 * \return The SOCKET_CLOSE event, never NULL: the caller frees it with Free_Event
 */
static SOPC_LooperEvent* Wait_Timeout_Close(const SOPC_TimeReference startTime)
{
    SOPC_LooperEvent* pEvent = NULL;
    WaitEventTimeout(socketsInputEvents, (void**) &pEvent, SOPC_SC_CONNECTION_TIMEOUT_MS + EXPIRY_MAX_DELAY_MS);
    ck_assert_ptr_nonnull(pEvent);
    ck_assert_uint_ge(SOPC_TimeReference_GetCurrent() - startTime, SOPC_SC_CONNECTION_TIMEOUT_MS - EARLY_MARGIN_MS);
    ck_assert_int_eq(SOCKET_CLOSE, pEvent->event);
    return pEvent;
}

/**
 * \brief Checks the closure of a connection on its timeout expiry, and its notification to the services layer.
 *
 * \param startTime  Time taken before the event that starts the timeout
 * \param socketIdx  Socket index of the connection
 * \param connIdx    Connection index
 */
static void Check_Timeout_Closed(const SOPC_TimeReference startTime, const uint32_t socketIdx, const uint32_t connIdx)
{
    SOPC_LooperEvent* pEvent = Wait_Timeout_Close(startTime);
    ck_assert_uint_eq(socketIdx, pEvent->eltId);
    ck_assert_uint_eq(connIdx, pEvent->auxParam);
    Free_Event(pEvent);
    Free_Event(Wait_Event(servicesEvents->events, SC_CONNECTION_TIMEOUT, scConfigIdx));
}

/**
 * \brief Posts a simulated socket event to the secure channels layer.
 */
static void Post_Socket_Event(const SOPC_Sockets_OutputEvent event,
                              const uint32_t eltId,
                              const uintptr_t params,
                              const uintptr_t auxParam)
{
    SOPC_ReturnStatus status = SOPC_EventHandler_Post(socketsEventHandler, (int32_t) event, eltId, params, auxParam);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
}

/**
 * \brief Waits for the Hello written on a socket by the client.
 *
 * \param socketIdx  Socket index
 */
static void Check_Hello_Written(const uint32_t socketIdx)
{
    SOPC_LooperEvent* pEvent = Wait_Event(socketsInputEvents, SOCKET_WRITE, socketIdx);
    const SOPC_Buffer* pBuffer = (const SOPC_Buffer*) pEvent->params;
    ck_assert_ptr_nonnull(pBuffer);
    ck_assert_uint_ge(pBuffer->length, SOPC_TCP_UA_HEADER_LENGTH);
    ck_assert_int_eq(0, memcmp(pBuffer->data, "HEL", MSG_TYPE_LENGTH));
    Free_Event(pEvent);
}

/**
 * \brief Opens a client reverse endpoint and requests a reverse secure channel on it.
 */
static void Open_Client_Reverse_Endpoint(void)
{
    reverseEpConfigIdx = SOPC_ToolkitClient_AddReverseEndpointConfig(sReverseEndpointUrl);
    ck_assert_uint_ne(0, reverseEpConfigIdx);
    SOPC_ReturnStatus status = SOPC_SecureChannels_EnqueueEvent(REVERSE_EP_OPEN, reverseEpConfigIdx, 0, 0);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    Free_Event(Wait_Event(socketsInputEvents, SOCKET_CREATE_LISTENER, reverseEpConfigIdx));
    Post_Socket_Event(SOCKET_LISTENER_OPENED, reverseEpConfigIdx, 0, LISTENER_SOCKET_IDX);

    status = SOPC_SecureChannels_EnqueueEvent(SC_REVERSE_CONNECT, reverseEpConfigIdx, (uintptr_t) scConfigIdx, 0);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
}

/**
 * \brief Simulates a server connection on the client reverse endpoint and its ReverseHello,
 *        and checks that the client sends Hello.
 *
 * \param[out] pTokenIdx  Connection index of the server connection (token connection)
 *
 * \return The socket index of the server connection
 */
static uint32_t Connect_Server(uint32_t* const pTokenIdx)
{
    const uint32_t socketIdx = nextSocketIdx;
    nextSocketIdx++;
    char* pPeerInfo = SOPC_strdup(sPeerInfo);
    ck_assert_ptr_nonnull(pPeerInfo);
    Post_Socket_Event(SOCKET_LISTENER_CONNECTION, reverseEpConfigIdx, (uintptr_t) pPeerInfo, socketIdx);
    SOPC_LooperEvent* pEvent = Wait_Event(socketsInputEvents, SOCKET_ACCEPTED_CONNECTION, socketIdx);
    *pTokenIdx = (uint32_t) pEvent->auxParam;
    Free_Event(pEvent);

    const SOPC_ReturnStatus status = Simulate_Received_Message(*pTokenIdx, sReverseHelloMsg);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    Check_Hello_Written(socketIdx);
    return socketIdx;
}

/**
 * \brief Requests a classic secure channel connection, simulates its socket connection
 *        and checks that the client sends Hello.
 *
 * \param[out] pConnIdx  Connection index of the request
 *
 * \return The socket index of the connection
 */
static uint32_t Connect_Classic_Client(uint32_t* const pConnIdx)
{
    const SOPC_ReturnStatus status = SOPC_SecureChannels_EnqueueEvent(SC_CONNECT, scConfigIdx, 0, 0);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    SOPC_LooperEvent* pEvent = NULL;
    WaitEvent(socketsInputEvents, (void**) &pEvent);
    ck_assert_ptr_nonnull(pEvent);
    ck_assert_int_eq(SOCKET_CREATE_CONNECTION, pEvent->event);
    *pConnIdx = pEvent->eltId;
    Free_Event(pEvent);

    const uint32_t socketIdx = nextSocketIdx;
    nextSocketIdx++;
    Post_Socket_Event(SOCKET_CREATED, *pConnIdx, 0, socketIdx);
    Post_Socket_Event(SOCKET_CONNECTION, *pConnIdx, 0, socketIdx);
    Check_Hello_Written(socketIdx);
    return socketIdx;
}

/**
 * \brief Test fixture: initializes the toolkit and adds a client secure channel configuration
 *        with security policy None to sEndpointUrl.
 */
static void Setup_Client_Reverse(void)
{
    SOPC_Log_Configuration logConfiguration = SOPC_Common_GetDefaultLogConfiguration();
    logConfiguration.logSysConfig.fileSystemLogConfig.logDirPath = "./check_sc_client_reverse_logs/";
    logConfiguration.logLevel = SOPC_LOG_LEVEL_DEBUG;
    SOPC_ReturnStatus status = SOPC_Common_Initialize(&logConfiguration, NULL);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    status = SOPC_Toolkit_Initialize(NULL);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    Check_SC_Init();

    memset(&scConfig, 0, sizeof(scConfig));
    SOPC_ClientConfig_Initialize(&clientConfig);
    scConfig.isClientSc = true;
    scConfig.clientConfigPtr = &clientConfig;
    scConfig.msgSecurityMode = OpcUa_MessageSecurityMode_None;
    scConfig.reqSecuPolicyUri = SOPC_SecurityPolicy_None_URI;
    scConfig.requestedLifetime = REQUESTED_LIFETIME_MS;
    scConfig.url = sEndpointUrl;
    scConfigIdx = SOPC_ToolkitClient_AddSecureChannelConfig(&scConfig);
    ck_assert_uint_ne(0, scConfigIdx);

    reverseEpConfigIdx = 0;
    nextSocketIdx = FIRST_SOCKET_IDX;
}

/**
 * \brief Test fixture: closes the reverse endpoint and waits for the end of its closure before clearing the toolkit.
 *        The tests closed all their connections, so the closure only closes the listener.
 */
static void Clear_Client_Reverse(void)
{
    if (0 != reverseEpConfigIdx)
    {
        const SOPC_ReturnStatus status = SOPC_SecureChannels_EnqueueEvent(REVERSE_EP_CLOSE, reverseEpConfigIdx, 0, 0);
        ck_assert_int_eq(SOPC_STATUS_OK, status);
        Free_Event(Wait_Event(servicesEvents->events, EP_REVERSE_CLOSED, reverseEpConfigIdx));
        Free_Event(Wait_Event(socketsInputEvents, SOCKET_CLOSE_LISTENER, LISTENER_SOCKET_IDX));
    }
    SOPC_Toolkit_Clear();
    Check_SC_Clear();
}

/* ReverseHello received RHE_DELAY_MS after the reverse connection request, then no ACK from the server:
 * the socket is closed and SC_CONNECTION_TIMEOUT is notified SOPC_SC_CONNECTION_TIMEOUT_MS after the ReverseHello,
 * not after the reverse connection request. */
START_TEST(test_client_reverse_timeout_restarted_on_rhe)
{
    uint32_t tokenIdx = 0;
    Open_Client_Reverse_Endpoint();
    // Delay of the server: no event to wait for
    SOPC_Sleep(RHE_DELAY_MS);
    const SOPC_TimeReference rheTime = SOPC_TimeReference_GetCurrent();
    const uint32_t socketIdx = Connect_Server(&tokenIdx);

    Check_Timeout_Closed(rheTime, socketIdx, tokenIdx);
}
END_TEST

/* The waiting connection index, released on ReverseHello reception, is reused by a new connection
 * REUSE_DELAY_MS after the reverse connection request. The establishment timer started on the request
 * must not close this new connection: it is closed SOPC_SC_CONNECTION_TIMEOUT_MS after its own request only. */
START_TEST(test_client_reverse_reused_waiting_index)
{
    uint32_t tokenIdx = 0;
    Open_Client_Reverse_Endpoint();
    const SOPC_TimeReference rheTime = SOPC_TimeReference_GetCurrent();
    const uint32_t tokenSocketIdx = Connect_Server(&tokenIdx);

    /*
     * Deducing index of the waiting connection, released on ReverseHello reception (waitingIdx).
     * Free connection indexes are allocated circularly:
     * - SC_REVERSE_CONNECT allocates the waiting connection, then the server connection
     *   (SOCKET_LISTENER_CONNECTION) allocates the next index: the token index.
     *   So the waiting index is the index just before the token index in [1, SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED]
     * - the classic connections then allocate all the free indexes from the one following the token index,
     *   so the waiting index is allocated last.
     * Example with 5 indexes: waiting 1, token 2, classic connections 3, 4, 5 then 1 (reused).
     */
    const uint32_t waitingIdx =
        (FIRST_CONNECTION_IDX == tokenIdx) ? SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED : tokenIdx - 1;
    const uint32_t nbClassicConnections = SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED - NB_REVERSE_CONNECTION_INDEXES;
    uint32_t reusedSocketIdx = 0;
    // Delay of the new connections: no event to wait for
    SOPC_Sleep(REUSE_DELAY_MS);
    const SOPC_TimeReference connectTime = SOPC_TimeReference_GetCurrent();
    for (uint32_t i = 0; i < nbClassicConnections; i++)
    {
        uint32_t connIdx = 0;
        const uint32_t socketIdx = Connect_Classic_Client(&connIdx);
        if (waitingIdx == connIdx)
        {
            reusedSocketIdx = socketIdx;
        }
    }
    ck_assert_msg(0 != reusedSocketIdx, "Waiting connection index %" PRIu32 " not reused", waitingIdx);

    // The token connection timeout expires first
    Check_Timeout_Closed(rheTime, tokenSocketIdx, tokenIdx);

    // Then the classic connections timeouts expire, in any order: the reused connection is not closed earlier
    // by the timer of the request
    bool reusedClosed = false;
    for (uint32_t i = 0; i < nbClassicConnections; i++)
    {
        SOPC_LooperEvent* pEvent = Wait_Timeout_Close(connectTime);
        if (reusedSocketIdx == pEvent->eltId)
        {
            ck_assert_uint_eq(waitingIdx, pEvent->auxParam);
            reusedClosed = true;
        }
        Free_Event(pEvent);
        Free_Event(Wait_Event(servicesEvents->events, SC_CONNECTION_TIMEOUT, scConfigIdx));
    }
    ck_assert(reusedClosed);
}
END_TEST

static Suite* tests_make_suite_client_reverse(void)
{
    Suite* s = suite_create("SC layer: client reverse connection establishment timeout");
    TCase* tc = tcase_create("Client reverse connection");
    tcase_add_checked_fixture(tc, Setup_Client_Reverse, Clear_Client_Reverse);
    tcase_set_timeout(tc, TEST_CASE_TIMEOUT_S);
    tcase_add_test(tc, test_client_reverse_timeout_restarted_on_rhe);
    tcase_add_test(tc, test_client_reverse_reused_waiting_index);
    suite_add_tcase(s, tc);
    return s;
}

int main(void)
{
    SRunner* sr = srunner_create(tests_make_suite_client_reverse());
    srunner_run_all(sr, CK_NORMAL);
    int numberFailed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (0 == numberFailed) ? EXIT_SUCCESS : EXIT_FAILURE;
}
