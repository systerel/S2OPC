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

#include "sopc_secure_connection_state_mgr.h"
#include "sopc_secure_connection_state_mgr_internal.h"
#include "sopc_secure_listener_state_mgr.h"

#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "opcua_statuscodes.h"

#include "sopc_assert.h"
#include "sopc_crypto_provider.h"
#include "sopc_date_time.h"
#include "sopc_encodeabletype.h"
#include "sopc_encoder.h"
#include "sopc_event_timer_manager.h"
#include "sopc_helper_string.h"
#include "sopc_logger.h"
#include "sopc_macros.h"
#include "sopc_mem_alloc.h"
#include "sopc_protocol_constants.h"
#include "sopc_secure_channels_api.h"
#include "sopc_secure_channels_api_internal.h"
#include "sopc_secure_channels_audit.h"
#include "sopc_secure_channels_internal_ctx.h"
#include "sopc_singly_linked_list.h"
#include "sopc_sockets_api.h"
#include "sopc_toolkit_config_internal.h"

bool SC_InitNewConnection(uint32_t* newConnectionIdx, char* peerInfo)
{
    bool result = false;
    SOPC_SecureConnection* scConnection = NULL;

    uint32_t connectionIdx = lastSecureConnectionArrayIdx;
    do
    {
        if (connectionIdx < SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED)
        {
            connectionIdx++; // Minimum used == 1 && Maximum used == MAX + 1
            if (secureConnectionsArray[connectionIdx].state == SECURE_CONNECTION_STATE_SC_CLOSED)
            {
                result = true;
            }
        }
        else
        {
            connectionIdx = 0; // 0 is reserved for indet => connectionIdx++ == 1 will be tested next time
        }
    } while (connectionIdx != lastSecureConnectionArrayIdx && !result);

    if (result)
    {
        scConnection = &(secureConnectionsArray[connectionIdx]);

        const SOPC_Common_EncodingConstants* encCfg = SOPC_Internal_Common_GetEncodingConstants();

        // Initialize TCP message properties
        scConnection->tcpMsgProperties.protocolVersion = SOPC_PROTOCOL_VERSION;
        scConnection->tcpMsgProperties.receiveBufferSize = encCfg->buffer_size;
        scConnection->tcpMsgProperties.sendBufferSize = encCfg->buffer_size;
        scConnection->tcpMsgProperties.receiveMaxMessageSize = encCfg->receive_max_msg_size;
        scConnection->tcpMsgProperties.sendMaxMessageSize = encCfg->send_max_msg_size;
        scConnection->tcpMsgProperties.receiveMaxChunkCount = encCfg->receive_max_nb_chunks;
        scConnection->tcpMsgProperties.sendMaxChunkCount = encCfg->send_max_nb_chunks;

        // Initialize TCP sequence properties
        scConnection->tcpSeqProperties.sentRequestIds = SOPC_SLinkedList_Create(0);
        if (NULL == scConnection->tcpSeqProperties.sentRequestIds)
        {
            result = false;
        }

        // Initialize peer info context (for server side)
        scConnection->peerInfo = SOPC_strdup(peerInfo);
        if (NULL != scConnection->peerInfo)
        {
            size_t peerInfoLen = strlen(scConnection->peerInfo);
            if (peerInfoLen > 0)
            {
                // Remove the last character '-' which is added for audit info purpose only
                scConnection->peerInfo[peerInfoLen - 1] = '\0';
            }
        }
        // Initialize alternative client audit info context (for server side)
        // Note: duplicate peer info for now, but it might be enriched on OPN with subject name for audit
        scConnection->altClientAuditInfo = peerInfo;

        // Initialize state
        scConnection->state = SECURE_CONNECTION_STATE_TCP_INIT;
    }

    if (result)
    {
        lastSecureConnectionArrayIdx = connectionIdx;
        *newConnectionIdx = connectionIdx;
    }

    return result;
}

static void SC_Client_ClearPendingRequest(uint32_t id, uintptr_t val)
{
    SOPC_UNUSED_ARG(id);
    SOPC_SentRequestMsg_Context* msgCtx = (SOPC_SentRequestMsg_Context*) val;
    if (NULL != msgCtx)
    {
        SOPC_EventTimer_Cancel(msgCtx->timerId);

        switch (msgCtx->msgType)
        {
        case SOPC_MSG_TYPE_SC_MSG:
            // Notifies the upper layer
            /* Note: always sends requestHandle (as client), no pending requests possible on server side */
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SND_FAILURE, msgCtx->scConnectionIdx,
                                   (uintptr_t) msgCtx->requestHandle, (uintptr_t) OpcUa_BadSecureChannelClosed);
            break;
        default:
            // Other cases are SC level requests pending: nothing to do
            break;
        }
        SOPC_Free(msgCtx);
    }
}

bool SC_CloseConnection(uint32_t connectionIdx, bool socketFailure)
{
    SOPC_SecureConnection* scConnection = NULL;
    bool result = false;
    if (connectionIdx > 0 && connectionIdx <= SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED)
    {
        scConnection = &(secureConnectionsArray[connectionIdx]);
        SOPC_SecureConnection_State prevState = scConnection->state;
        if (prevState != SECURE_CONNECTION_STATE_SC_CLOSED)
        {
            result = true;
            SOPC_ScInternalContext_ClearInputChunksContext(&scConnection->chunksCtx);

            // Clear TCP sequence properties
            SOPC_ASSERT(scConnection->tcpSeqProperties.sentRequestIds != NULL);

            SOPC_SLinkedList_Apply(scConnection->tcpSeqProperties.sentRequestIds, SC_Client_ClearPendingRequest);
            SOPC_SLinkedList_Delete(scConnection->tcpSeqProperties.sentRequestIds);
            scConnection->tcpSeqProperties.sentRequestIds = NULL;

            // Clear TCP asymmetric security properties
            if (scConnection->serverAsymmSecuInfo.clientCertificate != NULL)
            {
                SOPC_KeyManager_Certificate_Free(scConnection->serverAsymmSecuInfo.clientCertificate);
                scConnection->serverAsymmSecuInfo.clientCertificate = NULL;
            }
            // scConnection->serverAsymmSecuInfo.securityPolicyUri: do not free (pointer to config data)
            scConnection->serverAsymmSecuInfo.securityPolicyUri = NULL;

            if (scConnection->cryptoProvider != NULL)
            {
                SOPC_CryptoProvider_Free(scConnection->cryptoProvider);
                scConnection->cryptoProvider = NULL;
            }

            // Clear security sets
            if (scConnection->precedentSecuKeySets.receiverKeySet != NULL)
            {
                SOPC_KeySet_Delete(scConnection->precedentSecuKeySets.receiverKeySet);
                scConnection->precedentSecuKeySets.receiverKeySet = NULL;
            }

            if (scConnection->precedentSecuKeySets.senderKeySet != NULL)
            {
                SOPC_KeySet_Delete(scConnection->precedentSecuKeySets.senderKeySet);
                scConnection->precedentSecuKeySets.senderKeySet = NULL;
            }

            if (scConnection->currentSecuKeySets.receiverKeySet != NULL)
            {
                SOPC_KeySet_Delete(scConnection->currentSecuKeySets.receiverKeySet);
                scConnection->currentSecuKeySets.receiverKeySet = NULL;
            }

            if (scConnection->currentSecuKeySets.senderKeySet != NULL)
            {
                SOPC_KeySet_Delete(scConnection->currentSecuKeySets.senderKeySet);
                scConnection->currentSecuKeySets.senderKeySet = NULL;
            }

            // Clear nonce
            if (scConnection->clientNonce != NULL)
            {
                SOPC_SecretBuffer_DeleteClear(scConnection->clientNonce);
                scConnection->clientNonce = NULL;
            }

            // Clear peer info context
            SOPC_Free(scConnection->peerInfo);
            scConnection->peerInfo = NULL;

            // Clear alternative client audit info context
            SOPC_Free(scConnection->altClientAuditInfo);
            scConnection->altClientAuditInfo = NULL;

            if (!socketFailure)
            {
                // Close the underlying socket if it is not already closed
                SOPC_Sockets_EnqueueEvent(SOCKET_CLOSE, scConnection->socketIndex, (uintptr_t) NULL,
                                          (uintptr_t) connectionIdx);
            }

            SOPC_KeyManager_AsymmetricKey_Free(scConnection->privateKey);
            SOPC_KeyManager_Certificate_Free(scConnection->serverCertificate);
            SOPC_KeyManager_Certificate_Free(scConnection->clientCertificate);

            // Clear the rest (state=0 <=> SC_CLOSED)
            memset(scConnection, 0, sizeof(SOPC_SecureConnection));
            if (prevState == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                prevState == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
            {
                // Use closing state until service layer is notified and acknowledged the connection closure
                scConnection->state = SECURE_CONNECTION_STATE_SC_CLOSING;
            }
        }
    }
    return result;
}

/* Generation counter value of the last connection timer started.
 * It is global to all connections because a released connection is reset and its index is reused.
 * The event of a cancelled timer can already be posted, so the timer event handlers ignore an event
 * whose generation counter differs from the one of the current connection timer.
 */
static uint32_t connectionTimerGenerationCounter = 0;

/* Starts the connection timer raising timerEvent for the connection after delayMs.
 * The event carries the timer generation in its params. */
static SOPC_ReturnStatus SC_StartConnectionTimer(SOPC_SecureConnection* scConnection,
                                                 uint32_t connectionIdx,
                                                 SOPC_SecureChannels_TimerEvent timerEvent,
                                                 uint64_t delayMs)
{
    SOPC_ASSERT(NULL != scConnection);
    SOPC_ASSERT(connectionIdx > 0);
    SOPC_ASSERT(connectionIdx <= SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED);
    SOPC_LooperEvent event;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;

    connectionTimerGenerationCounter++;
    if (0 == connectionTimerGenerationCounter)
    {
        // 0 means that no timer was started on the connection, so it is skipped on wrap-around
        connectionTimerGenerationCounter++;
    }
    scConnection->connectionTimerGenerationCount = connectionTimerGenerationCounter;

    event.eltId = connectionIdx;
    event.event = (int32_t) timerEvent;
    event.params = (uintptr_t) connectionTimerGenerationCounter;
    event.auxParam = 0;
    scConnection->connectionTimeoutTimerId = SOPC_EventTimer_Create(secureChannelsTimerEventHandler, event, delayMs);

    if (0 == scConnection->connectionTimeoutTimerId)
    {
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                               "Services: connection=%" PRIu32 " connection timer creation failed (event=%" PRIi32 ")",
                               connectionIdx, (int32_t) timerEvent);
    }
    else
    {
        status = SOPC_STATUS_OK;
    }

    return status;
}

static SOPC_ReturnStatus SC_StartConnectionEstablishTimer(SOPC_SecureConnection* scConnection, uint32_t connectionIdx)
{
    return SC_StartConnectionTimer(scConnection, connectionIdx, TIMER_SC_CONNECTION_TIMEOUT,
                                   SOPC_SC_CONNECTION_TIMEOUT_MS);
}

/* Server reverse connection: replaces the connection establishment timer by the wait for Hello timer.
 * No timer is started if SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS is 0 (no limit). */
static SOPC_ReturnStatus SC_Server_StartReverseWaitHelloTimer(SOPC_SecureConnection* scConnection,
                                                              uint32_t connectionIdx)
{
    SOPC_ASSERT(NULL != scConnection);
    SOPC_ASSERT(scConnection->isServerConnection && scConnection->isReverseConnection);
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    SOPC_EventTimer_Cancel(scConnection->connectionTimeoutTimerId);
    scConnection->connectionTimeoutTimerId = 0;
#if SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS > 0
    status = SC_StartConnectionTimer(scConnection, connectionIdx, TIMER_SC_SERVER_REVERSE_HEL_WAIT,
                                     SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS);
#else
    SOPC_UNUSED_ARG(connectionIdx);
    // No timer is active, so a timeout event of the cancelled establishment timer is ignored
    scConnection->connectionTimerGenerationCount = 0;
#endif
    return status;
}

/* Reverse connection: the current connection timer is replaced by a new connection establishment timer,
 * which bounds the HEL/ACK/OPN sequence.
 * Server side: on Hello reception, it replaces the wait for Hello timer.
 * Client side: on ReverseHello reception, it replaces the establishment timer started
 *              on the reverse connection request. */
static bool SC_ReverseRestartEstablishTimer(SOPC_SecureConnection* scConnection, uint32_t connectionIdx)
{
    SOPC_ASSERT(NULL != scConnection);
    SOPC_ASSERT(scConnection->isReverseConnection);

    SOPC_EventTimer_Cancel(scConnection->connectionTimeoutTimerId);
    scConnection->connectionTimeoutTimerId = 0;
    SOPC_ReturnStatus status = SC_StartConnectionEstablishTimer(scConnection, connectionIdx);
    return SOPC_STATUS_OK == status;
}

static void SC_Server_StartReverseConnRetryTimer(uint32_t* timerId, uint32_t endpointConfigIdx, uint16_t reverseConnIdx)
{
    SOPC_ASSERT(NULL != timerId);
    SOPC_ASSERT(SOPC_IS_VALID_CLASSIC_EP_CONFIGURATION(endpointConfigIdx)); // Server EP (classic)
    SOPC_ASSERT(reverseConnIdx < SOPC_MAX_REVERSE_CLIENT_CONNECTIONS);
    SOPC_LooperEvent event;
    event.eltId = endpointConfigIdx;
    event.event = TIMER_SC_SERVER_REVERSE_CONN_RETRY;
    event.params = (uintptr_t) reverseConnIdx;
    event.auxParam = 0;

    *timerId = SOPC_EventTimer_Create(secureChannelsTimerEventHandler, event, SOPC_REVERSE_CONNECTION_RETRY_DELAY_MS);

    if (0 == *timerId)
    {
        // In case of failure we will only stop attempts
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                               "Services: epCfgIdx=%" PRIu32 " reverseConnIdx=%" PRIu16
                               " ReverseConnection timer creation failed, no retry will be done for this connection",
                               endpointConfigIdx, reverseConnIdx);
    }
}

static SOPC_ReturnStatus SC_Client_StartOPNrenewTimer(uint32_t* timerId, uint32_t connectionIdx, uint32_t timeoutMs)
{
    SOPC_ASSERT(NULL != timerId);
    SOPC_ASSERT(connectionIdx > 0);
    SOPC_ASSERT(connectionIdx <= SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED);
    SOPC_LooperEvent event;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    event.eltId = connectionIdx;
    event.event = TIMER_SC_CLIENT_OPN_RENEW;
    event.params = (uintptr_t) NULL;
    event.auxParam = 0;

    *timerId = SOPC_EventTimer_Create(secureChannelsTimerEventHandler, event, timeoutMs);

    if (0 == *timerId)
    {
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                               "Services: connection=%" PRIu32 " OPN renew timer creation failed", connectionIdx);
    }
    else
    {
        status = SOPC_STATUS_OK;
    }

    return status;
}

static SOPC_ReturnStatus SC_ClientTransition_ReceivedErrorMsg(SOPC_Buffer* errBuffer,
                                                              SOPC_StatusCode* errorStatus,
                                                              char** errorReason)
{
    SOPC_ASSERT(errorReason != NULL);
    SOPC_ASSERT(errBuffer != NULL);
    SOPC_ASSERT(errorStatus != NULL);
    char* result = NULL;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_String reason;
    SOPC_String_Initialize(&reason);

    // Read error code
    status = SOPC_UInt32_Read(errorStatus, errBuffer, 0);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_ReadWithLimitedLength(&reason, SOPC_TCP_UA_MAX_URL_AND_REASON_LENGTH, errBuffer, 0);
    }
    if (SOPC_STATUS_OK == status)
    {
        result = SOPC_String_GetCString(&reason);
        if (NULL == result)
        {
            result = SOPC_Calloc(1, sizeof(char)); // empty NULL ended string
            if (NULL == result)
            {
                status = SOPC_STATUS_OUT_OF_MEMORY;
            }
        }
    }
    SOPC_String_Clear(&reason);

    if (SOPC_STATUS_OK == status)
    {
        *errorReason = result;
    }
    return status;
}

static bool SC_Server_SendErrorMsgAndClose(uint32_t scConnectionIdx, SOPC_StatusCode errorStatus, const char* reason)
{
    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    SOPC_String tempString;
    SOPC_String_Initialize(&tempString);

    SOPC_Buffer* buffer = SOPC_Buffer_Create(SOPC_TCP_UA_ERR_MIN_MSG_LENGTH + SOPC_TCP_UA_MAX_URL_AND_REASON_LENGTH);

    if (buffer != NULL)
    {
        // Let size of the headers for the chunk manager
        status = SOPC_Buffer_SetDataLength(buffer, SOPC_TCP_UA_HEADER_LENGTH);

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_Buffer_SetPosition(buffer, SOPC_TCP_UA_HEADER_LENGTH);
        }
    }

    if (SOPC_STATUS_OK == status)
    {
        // This shall be one of the values listed in OPC UA TCP error codes table
        SOPC_StatusCode normalizedStatus = SOPC_StatusCode_ToTcpErrorCode(errorStatus);
        status = SOPC_UInt32_Write(&normalizedStatus, buffer, 0);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_AttachFromCstring(&tempString, reason);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_Write(&tempString, buffer, 0);
    }

    if (SOPC_STATUS_OK == status)
    {
        result = true;

        // Delay SC closure after ERR message treatment will be done by chunks manager
        // IMPORTANT NOTE: will be 2nd event to be treated (see ERR below)
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_CLOSE, scConnectionIdx, (uintptr_t) reason, errorStatus);

        // ERR will be treated before INT_SC_CLOSE since both added as next event
        // IMPORTANT NOTE: will be 1st event to be treated regarding INT_SC_CLOSE
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_ERR, scConnectionIdx, (uintptr_t) buffer, 0);
    }
    else if (buffer != NULL)
    {
        // Buffer will not be used anymore
        SOPC_Buffer_Delete(buffer);
    }

    SOPC_String_Clear(&tempString);

    return result;
}

static void SC_Client_SendCloseSecureChannelRequestAndClose(SOPC_SecureConnection* scConnection,
                                                            uint32_t scConnectionIdx,
                                                            SOPC_StatusCode errorStatus,
                                                            const char* reason)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_Buffer* msgBuffer;
    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    OpcUa_RequestHeader reqHeader;
    OpcUa_RequestHeader_Initialize(&reqHeader);
    OpcUa_CloseSecureChannelRequest cloReq;
    OpcUa_CloseSecureChannelRequest_Initialize(&cloReq);

    msgBuffer = SOPC_Buffer_Create(scConnection->tcpMsgProperties.sendBufferSize);

    if (msgBuffer != NULL)
    {
        // Let size of the headers for the chunk manager
        status = SOPC_Buffer_SetDataLength(msgBuffer, SOPC_UA_SYMMETRIC_SECURE_MESSAGE_HEADERS_LENGTH);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_Buffer_SetPosition(msgBuffer, SOPC_UA_SYMMETRIC_SECURE_MESSAGE_HEADERS_LENGTH);
        }

        // Fill header
        reqHeader.RequestHandle = scConnectionIdx;
        // TODO: reqHeader.AuditEntryId ?
        reqHeader.Timestamp = SOPC_Time_GetCurrentTimeUTC();
        reqHeader.TimeoutHint = 0; // TODO: define same timeout as the one set to set SC disconnected without response

        // Fill close request
        // No content to fill: it is an empty body !

        // Encode message in buffer
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_EncodeMsg_Type_Header_Body(msgBuffer, &OpcUa_CloseSecureChannelRequest_EncodeableType,
                                                     &OpcUa_RequestHeader_EncodeableType, (void*) &reqHeader,
                                                     (void*) &cloReq);
        }

        if (SOPC_STATUS_OK == status)
        {
            result = true;
            // Delay SC closure after CLO message treatment will be done by chunks manager
            // IMPORTANT NOTE: will be 2nd event to be treated (see CLO below)
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_CLOSE, scConnectionIdx, (uintptr_t) reason,
                                                           errorStatus);

            // CLO will be treated before INT_SC_CLOSE since both added as next event
            // IMPORTANT NOTE: will be 1st event to be treated regarding INT_SC_CLOSE
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_CLO, scConnectionIdx, (uintptr_t) msgBuffer,
                                                           0); // no request Id context in request
        }
        else if (msgBuffer != NULL)
        {
            // Buffer will not be used anymore
            SOPC_Buffer_Delete(msgBuffer);
        }
    }

    OpcUa_RequestHeader_Clear(&reqHeader);
    OpcUa_CloseSecureChannelRequest_Clear(&cloReq);

    if (!result)
    {
        // Immediately close the connection if failed
        if (SC_CloseConnection(scConnectionIdx, false))
        {
            // Notify services in case of successful closure
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_DISCONNECTED, scConnectionIdx, (uintptr_t) 0,
                                   OpcUa_BadSecureChannelClosed);
        }
    }
}

static void SC_CloseSecureConnection(
    SOPC_SecureConnection* scConnection,
    uint32_t scConnectionIdx,
    bool immediateClose, /* Flag to indicate if we immediately close the socket connection or gently (error message)*/
    bool socketFailure,  /* Flag indicating if the socket connection is already closed */
    SOPC_StatusCode errorStatus,
    const char* reason,
    OpcUa_RequestHeader* reqHeader) /* Optional request header for audit (server side only) */
{
    SOPC_ASSERT((socketFailure && immediateClose) || !socketFailure); // socketFailure == true => immediateClose == true
    SOPC_ASSERT(scConnection != NULL);
    uint32_t serverEndpointConfigIdx = 0;
    uint32_t scConfigIdx = scConnection->secureChannelConfigIdx;
    const bool isScConnected = (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                                scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW);

    if (!isScConnected)
    {
        // De-activate of SC connection timeout
        SOPC_EventTimer_Cancel(scConnection->connectionTimeoutTimerId);
        scConnection->connectionTimeoutTimerId = 0;
    }
    if (!scConnection->isServerConnection)
    {
        SOPC_ASSERT(NULL == reqHeader);
        // CLIENT case
        if (isScConnected)
        {
            // De-activate of security token renew timeout
            SOPC_EventTimer_Cancel(scConnection->secuTokenRenewTimerId);

            // Client shall alway send a close secure channel message request before closing socket

            if (!immediateClose)
            {
                SC_Client_SendCloseSecureChannelRequestAndClose(scConnection, scConnectionIdx, errorStatus, reason);
            }
            else
            {
                // Immediatly close the connection if failed or socket failure (no close message could be send)
                if (SC_CloseConnection(scConnectionIdx, socketFailure))
                {
                    // Notify services in case of successful closure
                    SOPC_EventHandler_Post(secureChannelsEventHandler, SC_DISCONNECTED, scConnectionIdx, (uintptr_t) 0,
                                           errorStatus);
                }
            }
        }
        else if (scConnection->state != SECURE_CONNECTION_STATE_SC_CLOSED &&
                 scConnection->state != SECURE_CONNECTION_STATE_SC_CLOSING &&
                 SC_CloseConnection(scConnectionIdx, socketFailure))
        { // => Immediate close
            // Notify services in case of successful closure
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_CONNECTION_TIMEOUT,
                                   scConfigIdx, // SC config idx
                                   (uintptr_t) NULL, 0);
        }
    }
    else
    {
        SOPC_Audit_TriggerEvent_CloseSecuredChannel(reason, errorStatus, reqHeader, scConnection);
        // SERVER case
        if (scConnection->state != SECURE_CONNECTION_STATE_SC_CLOSED &&
            scConnection->state != SECURE_CONNECTION_STATE_SC_CLOSING)
        {
            // Secure Channel is NOT closed nor in init state
            if (!immediateClose)
            {
                bool result = false;
                if (scConnection->state >= SECURE_CONNECTION_STATE_TCP_INIT)
                {
                    // If the connection is initialized:
                    // Server shall alway send a ERR message before closing socket
                    if (OpcUa_BadSecurityChecksFailed == errorStatus)
                    {
                        // Reason shall not provide more information in this case
                        reason = "";
                    }
                    result = SC_Server_SendErrorMsgAndClose(scConnectionIdx, errorStatus, reason);
                }
                if (!result)
                {
                    immediateClose = true;
                }
            }
            if (immediateClose)
            {
                serverEndpointConfigIdx = scConnection->serverEndpointConfigIdx;
                // Manage reverse connections retry attempts
                // (only when connection never established and EP is not closed)
                if (scConnection->isReverseConnection && scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED &&
                    scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
                {
                    SOPC_ASSERT(scConnection->serverReverseConnIdx < SOPC_MAX_REVERSE_CLIENT_CONNECTIONS);
                    SOPC_SecureListener* scListener = &secureListenersArray[serverEndpointConfigIdx];

                    if (scListener->state != SECURE_LISTENER_STATE_CLOSED)
                    {
                        // Configure a timer for next reverse connection attempt to client if listener is not closed
                        SC_Server_StartReverseConnRetryTimer(
                            &scListener->reverseConnRetryTimerIds[scConnection->serverReverseConnIdx],
                            scConnection->serverEndpointConfigIdx, scConnection->serverReverseConnIdx);
                    }
                }

                // Immediately close the connection if failed
                if (SC_CloseConnection(scConnectionIdx, socketFailure))
                {
                    scConnection = NULL; // Closed connection
                    if (isScConnected)
                    {
                        // Notify services in case of successful closure of a SC connected
                        SOPC_EventHandler_Post(secureChannelsEventHandler, SC_DISCONNECTED, scConnectionIdx,
                                               (uintptr_t) scConfigIdx, OpcUa_BadSecureChannelClosed);
                    }
                    // Server side: notify listener that connection closed
                    SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_DISCONNECTED, serverEndpointConfigIdx,
                                                                   (uintptr_t) NULL, scConnectionIdx);
                }
            }
        }
        if (NULL != reqHeader)
        {
            SOPC_EncodeableObject_Delete(&OpcUa_RequestHeader_EncodeableType, (void**) &reqHeader);
        }
    }
}

static bool SC_ReadAndCheckOpcUaMessageType(SOPC_EncodeableType* msgType, SOPC_Buffer* msgBuffer)
{
    SOPC_ASSERT(msgBuffer != NULL);
    SOPC_EncodeableType* msgEncType = NULL;
    SOPC_ReturnStatus status = SOPC_MsgBodyType_Read(msgBuffer, &msgEncType);
    return (status == SOPC_STATUS_OK) && (msgEncType == msgType);
}

// TODO: for each use case (client/server) the secret buffer is not adapted => avoid useless copy of nonces
static bool SC_DeriveSymmetricKeySets(bool isServer,
                                      SOPC_CryptoProvider* cryptoProvider,
                                      SOPC_SecretBuffer* clientNonce,
                                      SOPC_SecretBuffer* serverNonce,
                                      SOPC_SC_SecurityKeySets* keySets,
                                      SOPC_StatusCode* errorStatus)
{
    SOPC_ASSERT(cryptoProvider != NULL);
    SOPC_ASSERT(clientNonce != NULL);
    SOPC_ASSERT(serverNonce != NULL);
    SOPC_ASSERT(keySets != NULL);
    SOPC_ASSERT(NULL != errorStatus);

    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;

    uint32_t encryptKeyLength = 0;
    uint32_t signKeyLength = 0;
    uint32_t initVectorLength = 0;
    uint32_t secureChannelLength = 0;

    status = SOPC_CryptoProvider_DeriveGetLengths(cryptoProvider, &encryptKeyLength, &signKeyLength, &initVectorLength);

    if (SOPC_STATUS_OK == status)
    {
        result = true;
    }
    else
    {
        *errorStatus = OpcUa_BadTcpInternalError;
    }

    if (result)
    {
        SOPC_SC_SecurityKeySet* pks = NULL;
        keySets->receiverKeySet = SOPC_KeySet_Create();
        keySets->senderKeySet = SOPC_KeySet_Create();
        pks = keySets->receiverKeySet;
        if (NULL != pks)
        {
            pks->signKey = SOPC_SecretBuffer_New(signKeyLength);
            pks->encryptKey = SOPC_SecretBuffer_New(encryptKeyLength);
            pks->initVector = SOPC_SecretBuffer_New(initVectorLength);
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadOutOfMemory;
        }
        pks = keySets->senderKeySet;
        if (NULL != pks)
        {
            pks->signKey = SOPC_SecretBuffer_New(signKeyLength);
            pks->encryptKey = SOPC_SecretBuffer_New(encryptKeyLength);
            pks->initVector = SOPC_SecretBuffer_New(initVectorLength);
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadOutOfMemory;
        }
    }

    if (result)
    {
        status = SOPC_CryptoProvider_SymmetricGetLength_SecureChannelNonce(cryptoProvider, &secureChannelLength);

        if (SOPC_STATUS_OK == status)
        {
            result = true;
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadTcpInternalError;
        }
    }

    // Check nonce length is correct for current security policy
    if (result)
    {
        if (SOPC_SecretBuffer_GetLength(serverNonce) != secureChannelLength ||
            SOPC_SecretBuffer_GetLength(clientNonce) != secureChannelLength)
        {
            result = false;
            *errorStatus = OpcUa_BadNonceInvalid;
        }
    }

    if (result)
    {
        // Generate the symmetric keys
        if (!isServer)
        {
            status = SOPC_CryptoProvider_DeriveKeySetsClient(
                cryptoProvider, clientNonce, SOPC_SecretBuffer_Expose(serverNonce),
                SOPC_SecretBuffer_GetLength(serverNonce), keySets->senderKeySet, keySets->receiverKeySet);
        }
        else
        {
            status = SOPC_CryptoProvider_DeriveKeySetsServer(cryptoProvider, SOPC_SecretBuffer_Expose(clientNonce),
                                                             SOPC_SecretBuffer_GetLength(clientNonce), serverNonce,
                                                             keySets->receiverKeySet, keySets->senderKeySet);
        }
        if (SOPC_STATUS_OK != status)
        {
            result = false;
            *errorStatus = OpcUa_BadTcpInternalError;
        }
    }

    return result;
}

static bool SC_ClientTransition_TcpInit_To_TcpNegotiate(SOPC_SecureConnection* scConnection, uint32_t scConnectionIdx)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_Buffer* msgBuffer;
    SOPC_SecureChannel_Config* scConfig =
        SOPC_ToolkitClient_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_TCP_INIT);

    // Create OPC UA TCP Hello message
    // Max size of buffer is message minimum size + URL bytes length
    msgBuffer = SOPC_Buffer_Create(SOPC_TCP_UA_HEL_MIN_MSG_LENGTH + SOPC_TCP_UA_MAX_URL_AND_REASON_LENGTH);

    if (msgBuffer != NULL && scConfig != NULL)
    {
        // Let size of the header for the chunk manager
        status = SOPC_Buffer_SetDataLength(msgBuffer, SOPC_TCP_UA_HEADER_LENGTH);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_Buffer_SetPosition(msgBuffer, SOPC_TCP_UA_HEADER_LENGTH);
        }
        // Encode Hello message body
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.protocolVersion, msgBuffer, 0);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.receiveBufferSize, msgBuffer, 0);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.sendBufferSize, msgBuffer, 0);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.receiveMaxMessageSize, msgBuffer, 0);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.receiveMaxChunkCount, msgBuffer, 0);
        }
        if (SOPC_STATUS_OK == status)
        {
            SOPC_String tmpString;
            SOPC_String_Initialize(&tmpString);
            status = SOPC_String_CopyFromCString(&tmpString, scConfig->url);
            if (SOPC_STATUS_OK == status)
            {
                status = SOPC_String_Write(&tmpString, msgBuffer, 0);
            }
            SOPC_String_Clear(&tmpString);
        }

        if (SOPC_STATUS_OK == status)
        {
            result = true;
        }
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_TCP_NEGOTIATE;
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_HEL, scConnectionIdx, (uintptr_t) msgBuffer, 0);
    }
    else if (msgBuffer != NULL)
    {
        // Buffer will not be used anymore
        SOPC_Buffer_Delete(msgBuffer);
    }

    return result;
}

static void SC_ClientTransition_Connected_To_Disconnected(SOPC_SecureConnection* scConnection, uint32_t scConnectionIdx)
{
    SOPC_ASSERT(scConnection != NULL);

    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW);

    SC_Client_SendCloseSecureChannelRequestAndClose(scConnection, scConnectionIdx, OpcUa_BadSecureChannelClosed,
                                                    "Secure channel requested to be closed by client");
}

static bool SC_ClientPrepareTransition_TcpReverseInit_To_TcpInit(SOPC_Buffer* rheMsgBuffer,
                                                                 char** serverURI,
                                                                 char** serverURL)
{
    SOPC_ASSERT(rheMsgBuffer != NULL);
    SOPC_ASSERT(serverURI != NULL);
    SOPC_ASSERT(serverURL != NULL);

    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_String sopcServerURI;
    SOPC_String sopcServerURL;
    SOPC_String_Initialize(&sopcServerURI);
    SOPC_String_Initialize(&sopcServerURL);

    result = true;

    // Read the ReverseHello message content

    // Read serverURI
    status = SOPC_String_Read(&sopcServerURI, rheMsgBuffer, 0);

    // Read clientURL
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_Read(&sopcServerURL, rheMsgBuffer, 0);
    }

    if (SOPC_STATUS_OK == status)
    {
        result = true;
        *serverURI = SOPC_String_GetCString(&sopcServerURI);
        SOPC_String_Clear(&sopcServerURI);
        *serverURL = SOPC_String_GetCString(&sopcServerURL);
        SOPC_String_Clear(&sopcServerURL);
    }

    SOPC_String_Clear(&sopcServerURI);
    SOPC_String_Clear(&sopcServerURL);

    return result;
}

static bool SC_ClientTransition_TcpNegotiate_To_ScInit(SOPC_SecureConnection* scConnection, SOPC_Buffer* ackMsgBuffer)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(ackMsgBuffer != NULL);
    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    uint32_t tempValue = 0;

    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_TCP_NEGOTIATE);
    SOPC_ASSERT(!scConnection->isServerConnection);

    result = true;

    // Read the Acknowledge message content

    // Read protocol version of server
    status = SOPC_UInt32_Read(&tempValue, ackMsgBuffer, 0);
    if (SOPC_STATUS_OK == status)
    {
        // Check protocol version compatible
        if (scConnection->tcpMsgProperties.protocolVersion > tempValue)
        {
            // Use last version supported by the server
            scConnection->tcpMsgProperties.protocolVersion = tempValue;
        } // else => server will return the last version it supports
    }

    // ReceiveBufferSize
    if (SOPC_STATUS_OK == status)
    {
        // Read receive buffer size of SERVER
        status = SOPC_UInt32_Read(&tempValue, ackMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            // Adapt send buffer size if needed
            if (scConnection->tcpMsgProperties.sendBufferSize > tempValue)
            {
                if (tempValue >= SOPC_TCP_UA_MIN_BUFFER_SIZE)
                {
                    scConnection->tcpMsgProperties.sendBufferSize = tempValue;
                }
                else
                {
                    status = SOPC_STATUS_INVALID_PARAMETERS;
                }
            }
            else if (scConnection->tcpMsgProperties.sendBufferSize < tempValue)
            {
                // shall not be larger than what requested in Hello message
                status = SOPC_STATUS_INVALID_PARAMETERS;
            }
        }
    }

    // SendBufferSize
    if (SOPC_STATUS_OK == status)
    {
        // Read sending buffer size of SERVER
        status = SOPC_UInt32_Read(&tempValue, ackMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            // Check size and adapt receive buffer size if needed
            if (scConnection->tcpMsgProperties.receiveBufferSize > tempValue)
            {
                if (tempValue >= SOPC_TCP_UA_MIN_BUFFER_SIZE)
                {
                    scConnection->tcpMsgProperties.receiveBufferSize = tempValue;
                }
                else
                {
                    status = SOPC_STATUS_INVALID_PARAMETERS;
                }
            }
            else if (scConnection->tcpMsgProperties.receiveBufferSize < tempValue)
            {
                // shall not be larger than what requested in Hello message
                status = SOPC_STATUS_INVALID_PARAMETERS;
            }
        }
    }

    // MaxMessageSize of SERVER: request received by server => sent by client
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Read(&tempValue, ackMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            if (tempValue != 0 && (scConnection->tcpMsgProperties.sendMaxMessageSize > tempValue ||
                                   scConnection->tcpMsgProperties.sendMaxMessageSize == 0))
            {
                scConnection->tcpMsgProperties.sendMaxMessageSize = tempValue;
            }
            // if "<" => OK since it is the maximum size requested by server will never be reached
        }
    }

    // MaxChunkCount of SERVER: request received by server => sent by client
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Read(&tempValue, ackMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            if (tempValue != 0 && (scConnection->tcpMsgProperties.sendMaxChunkCount > tempValue ||
                                   scConnection->tcpMsgProperties.sendMaxChunkCount == 0))
            {
                scConnection->tcpMsgProperties.sendMaxChunkCount = tempValue;
            }
        }
    }

    if (SOPC_STATUS_OK != status)
    {
        result = false;
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_INIT;
    }

    return result;
}

static bool SC_ClientTransitionHelper_SendOPN(SOPC_SecureConnection* scConnection,
                                              uint32_t scConnectionIdx,
                                              bool isRenewal)
{
    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    SOPC_SecureChannel_Config* config = NULL;
    SOPC_Buffer* opnMsgBuffer = NULL;
    OpcUa_RequestHeader reqHeader;
    OpcUa_RequestHeader_Initialize(&reqHeader);
    OpcUa_OpenSecureChannelRequest opnReq;
    OpcUa_OpenSecureChannelRequest_Initialize(&opnReq);
    const uint8_t* bytes = NULL;

    config = SOPC_ToolkitClient_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    SOPC_ASSERT(config != NULL);

    result = true;

    // Create crypto provider if necessary
    if (!isRenewal)
    {
        SOPC_ASSERT(NULL == scConnection->cryptoProvider);
        scConnection->cryptoProvider = SOPC_CryptoProvider_Create(config->reqSecuPolicyUri);
        if (NULL == scConnection->cryptoProvider)
        {
            result = false;
        }
    }

    if (result)
    {
        // Write the OPN request message
        opnMsgBuffer = SOPC_Buffer_Create(scConnection->tcpMsgProperties.sendBufferSize);
        if (NULL == opnMsgBuffer)
        {
            result = false;
        }
    }
    // Note: do not let size of headers for chunks manager since it is not a fixed size

    if (result)
    {
        // Fill request header
        reqHeader.RequestHandle = scConnectionIdx;
        reqHeader.Timestamp = SOPC_Time_GetCurrentTimeUTC();
        // TODO: reqHeader.AuditEntryId ?
        reqHeader.TimeoutHint = 0; // TODO: define same timeout as the one set to set SC disconnected without response

        // Fill the OPN body
        opnReq.ClientProtocolVersion = scConnection->tcpMsgProperties.protocolVersion;
        if (!isRenewal)
        {
            opnReq.RequestType = OpcUa_SecurityTokenRequestType_Issue;
        }
        else
        {
            opnReq.RequestType = OpcUa_SecurityTokenRequestType_Renew;
        }

        opnReq.SecurityMode = config->msgSecurityMode;

        if (config->msgSecurityMode != OpcUa_MessageSecurityMode_None)
        {
            status = SOPC_CryptoProvider_GenerateSecureChannelNonce(scConnection->cryptoProvider,
                                                                    &scConnection->clientNonce);

            if (SOPC_STATUS_OK == status)
            {
                uint32_t length = SOPC_SecretBuffer_GetLength(scConnection->clientNonce);
                if (length <= INT32_MAX)
                {
                    bytes = SOPC_SecretBuffer_Expose(scConnection->clientNonce);
                    status = SOPC_ByteString_CopyFromBytes(&opnReq.ClientNonce, bytes, (int32_t) length);
                }
                else
                {
                    status = SOPC_STATUS_NOK;
                }
            }

            if (status != SOPC_STATUS_OK)
            {
                result = false;
            }
        }

        if (config->requestedLifetime >= SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME)
        {
            opnReq.RequestedLifetime = config->requestedLifetime;
        }
        else
        {
            SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                     "ScStateMgr: OPN requested lifetime set to minimum value %d instead of %" PRIu32,
                                     SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME, config->requestedLifetime);
            opnReq.RequestedLifetime = SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME;
        }

        // Encode the OPN message
        status =
            SOPC_EncodeMsg_Type_Header_Body(opnMsgBuffer, &OpcUa_OpenSecureChannelRequest_EncodeableType,
                                            &OpcUa_RequestHeader_EncodeableType, (void*) &reqHeader, (void*) &opnReq);

        if (SOPC_STATUS_OK != status)
        {
            result = false;
        }
    }

    if (result)
    {
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_OPN, scConnectionIdx, (uintptr_t) opnMsgBuffer, 0);
    }
    else
    {
        SOPC_Buffer_Delete(opnMsgBuffer);
    }

    OpcUa_RequestHeader_Clear(&reqHeader);
    OpcUa_OpenSecureChannelRequest_Clear(&opnReq);

    return result;
}

static bool SC_ClientTransition_ScInit_To_ScConnecting(SOPC_SecureConnection* scConnection, uint32_t scConnectionIdx)
{
    bool result = false;

    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_INIT);
    result = SC_ClientTransitionHelper_SendOPN(scConnection, scConnectionIdx, false);

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTING;
    }

    return result;
}

static bool SC_ClientTransition_ScConnected_To_ScConnectedRenew(SOPC_SecureConnection* scConnection,
                                                                uint32_t scConnectionIdx)
{
    bool result = false;

    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED);
    result = SC_ClientTransitionHelper_SendOPN(scConnection, scConnectionIdx, true);

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW;
    }

    return result;
}

static bool SC_ClientTransitionHelper_ReceiveOPN(SOPC_SecureConnection* scConnection,
                                                 SOPC_SecureChannel_Config* scConfig,
                                                 uint32_t scConnectionIdx,
                                                 SOPC_Buffer* opnRespBuffer,
                                                 bool isOPNrenew,
                                                 SOPC_StatusCode* errorStatus)
{
    SOPC_ASSERT(NULL != errorStatus);

    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    OpcUa_ResponseHeader* respHeader = NULL;
    OpcUa_OpenSecureChannelResponse* opnResp = NULL;
    SOPC_SC_SecurityKeySets newSecuKeySets;

    memset(&newSecuKeySets, 0, sizeof(newSecuKeySets));

    status = SOPC_DecodeMsg_HeaderOrBody(opnRespBuffer, &OpcUa_ResponseHeader_EncodeableType, (void**) &respHeader);
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ASSERT(respHeader != NULL);
        result = true;
    }
    else
    {
        *errorStatus = OpcUa_BadDecodingError;
    }

    if (result)
    {
        // TODO: check timestamp ?
        if ((respHeader->ServiceResult & SOPC_GoodStatusOppositeMask) != 0)
        {
            result = false;
            *errorStatus = respHeader->ServiceResult;
        }
        if (respHeader->RequestHandle != scConnectionIdx)
        {
            result = false;
            *errorStatus = OpcUa_BadSecurityChecksFailed;
        }
    }

    if (result)
    {
        // Decode message
        status = SOPC_DecodeMsg_HeaderOrBody(opnRespBuffer, &OpcUa_OpenSecureChannelResponse_EncodeableType,
                                             (void**) &opnResp);
        if (SOPC_STATUS_OK != status)
        {
            result = false;
            *errorStatus = OpcUa_BadDecodingError;
        }
    }

    if (result)
    {
        // Check protocol version
        if (scConnection->tcpMsgProperties.protocolVersion != opnResp->ServerProtocolVersion)
        {
            // Note: since property was already adapted to server on ACK, it shall be the same
            result = false;
            *errorStatus = OpcUa_BadProtocolVersionUnsupported;
        }

        if (!isOPNrenew)
        {
            // Check chanel Id and security token provided by the server
            if (0 == opnResp->SecurityToken.ChannelId ||
                scConnection->clientSecureChannelId != opnResp->SecurityToken.ChannelId || // same Id at TCP level
                0 == opnResp->SecurityToken.TokenId)
            {
                result = false;
                *errorStatus = OpcUa_BadSecureChannelIdInvalid;
            }
            // Clear temporary context
            scConnection->clientSecureChannelId = 0;
        }
        else
        {
            // Check channel Id provided by the server is the same
            // and security token is defined and different from the current one
            if (opnResp->SecurityToken.ChannelId != scConnection->currentSecurityToken.secureChannelId ||
                0 == opnResp->SecurityToken.TokenId ||
                opnResp->SecurityToken.TokenId == scConnection->currentSecurityToken.tokenId)
            {
                result = false;
                *errorStatus = OpcUa_BadSecureChannelIdInvalid;
            }
        }
    }

    if (result)
    {
        // Retrieve the server nonce and generate key sets if applicable
        SOPC_ASSERT(opnResp != NULL);

        if (OpcUa_MessageSecurityMode_None == scConfig->msgSecurityMode)
        {
            if (opnResp->ServerNonce.Length > 0)
            {
                // Unexpected token
                SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                         "ScStateMgr: OPN resp decoding: unexpected token in None security mode");
            }
        }
        else
        {
            SOPC_ASSERT(scConnection->clientNonce != NULL);

            if (opnResp->ServerNonce.Length <= 0)
            {
                result = false;
                *errorStatus = OpcUa_BadNonceInvalid;
            }

            if (result)
            {
                SOPC_SecretBuffer* secretServerNonce = SOPC_SecretBuffer_NewFromExposedBuffer(
                    opnResp->ServerNonce.Data, (uint32_t) opnResp->ServerNonce.Length);
                if (secretServerNonce != NULL)
                {
                    result = SC_DeriveSymmetricKeySets(false, scConnection->cryptoProvider, scConnection->clientNonce,
                                                       secretServerNonce, &newSecuKeySets, errorStatus);
                    SOPC_SecretBuffer_DeleteClear(secretServerNonce);
                }
                else
                {
                    result = false;
                    *errorStatus = OpcUa_BadNonceInvalid;
                }
            }

            SOPC_SecretBuffer_DeleteClear(scConnection->clientNonce);
            scConnection->clientNonce = NULL;
        }
    }

    if (result)
    {
        if (isOPNrenew)
        {
            // Clear and update precedent key set
            SOPC_KeySet_Delete(scConnection->precedentSecuKeySets.receiverKeySet);
            SOPC_KeySet_Delete(scConnection->precedentSecuKeySets.senderKeySet);
            scConnection->precedentSecuKeySets = scConnection->currentSecuKeySets;
            // Set current security token properties as precedent one
            scConnection->precedentSecurityToken = scConnection->currentSecurityToken;
        }
        else
        {
            // Set the secure channel id in config
            scConfig->secureChannelId = opnResp->SecurityToken.ChannelId;
        }

        // Define the current security key set
        scConnection->currentSecuKeySets = newSecuKeySets;

        // Define the current security token properties
        scConnection->currentSecurityToken.secureChannelId = opnResp->SecurityToken.ChannelId;
        scConnection->currentSecurityToken.tokenId = opnResp->SecurityToken.TokenId;
        scConnection->currentSecurityToken.createdAt = opnResp->SecurityToken.CreatedAt;
        scConnection->currentSecurityToken.revisedLifetime = opnResp->SecurityToken.RevisedLifetime;
        scConnection->currentSecurityToken.lifetimeEndTimeRef = SOPC_TimeReference_AddMilliseconds(
            SOPC_TimeReference_GetCurrent(), scConnection->currentSecurityToken.revisedLifetime);

        // Add timer to renew the secure channel security token before expiration
        // Part 4 1.03: "Clients should request a new SecurityToken after 75% of its lifetime elapsed"
        status = SC_Client_StartOPNrenewTimer(&(scConnection->secuTokenRenewTimerId), scConnectionIdx,
                                              scConnection->currentSecurityToken.revisedLifetime * 3 / 4);
        if (status == SOPC_STATUS_NOK)
        {
            result = false;
            *errorStatus = OpcUa_BadResourceUnavailable;
        }
    }
    else
    {
        // Clear new key set because scConnection does not point at it
        SOPC_KeySet_Delete(newSecuKeySets.receiverKeySet);
        SOPC_KeySet_Delete(newSecuKeySets.senderKeySet);
    }

    SOPC_EncodeableObject_Delete(&OpcUa_ResponseHeader_EncodeableType, (void**) &respHeader);
    SOPC_EncodeableObject_Delete(&OpcUa_OpenSecureChannelResponse_EncodeableType, (void**) &opnResp);

    return result;
}

static bool SC_ClientTransition_ScConnecting_To_ScConnected(SOPC_SecureConnection* scConnection,
                                                            uint32_t scConnectionIdx,
                                                            SOPC_Buffer* opnRespBuffer,
                                                            SOPC_StatusCode* errorStatus)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTING);
    SOPC_ASSERT(!scConnection->isServerConnection);
    SOPC_ASSERT(opnRespBuffer != NULL);
    SOPC_SecureChannel_Config* scConfig =
        SOPC_ToolkitClient_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    SOPC_ASSERT(scConfig != NULL);
    bool result = false;

    result = SC_ClientTransitionHelper_ReceiveOPN(scConnection, scConfig, scConnectionIdx, opnRespBuffer, false,
                                                  errorStatus);

    if (result)
    {
        // Set the maximum message length
        scConfig->internalProtocolData = scConnection->tcpMsgProperties.sendMaxMessageSize;
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTED;
    }

    return result;
}

static bool SC_ClientTransition_ScConnectedRenew_To_ScConnected(SOPC_SecureConnection* scConnection,
                                                                uint32_t scConnectionIdx,
                                                                SOPC_Buffer* opnRespBuffer,
                                                                SOPC_StatusCode* errorStatus)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW);
    SOPC_ASSERT(!scConnection->isServerConnection);
    SOPC_ASSERT(opnRespBuffer != NULL);
    SOPC_SecureChannel_Config* scConfig =
        SOPC_ToolkitClient_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    SOPC_ASSERT(scConfig != NULL);
    bool result = false;

    result =
        SC_ClientTransitionHelper_ReceiveOPN(scConnection, scConfig, scConnectionIdx, opnRespBuffer, true, errorStatus);

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTED;
    }

    return result;
}

static bool SC_ServerTransition_TcpInit_To_TcpNegotiate(SOPC_SecureConnection* scConnection,
                                                        SOPC_Buffer* helloMsgBuffer,
                                                        SOPC_StatusCode* errorStatus)
{
    // Note: errorStatus must be an error allowed in OPC UA TCP error message (part 6 Table 38)
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(NULL != errorStatus);

    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_Endpoint_Config* epConfig = NULL;
    SOPC_String epUrl;
    SOPC_String_Initialize(&epUrl);
    SOPC_String url;
    SOPC_String_Initialize(&url);
    uint32_t tempValue = 0;

    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(helloMsgBuffer != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_TCP_INIT);
    SOPC_ASSERT(scConnection->isServerConnection);

    epConfig = SOPC_ToolkitServer_GetEndpointConfig(scConnection->serverEndpointConfigIdx);
    result = true;

    // Read the Hello message content

    // Read protocol version of server
    if (epConfig != NULL)
    {
        status = SOPC_UInt32_Read(&tempValue, helloMsgBuffer, 0);
    }
    else
    {
        result = false;
        *errorStatus = OpcUa_BadInternalError;
    }
    if (result && SOPC_STATUS_OK == status)
    {
        // Check protocol version compatible
        if (scConnection->tcpMsgProperties.protocolVersion > tempValue)
        {
            // Use last version supported by the client
            scConnection->tcpMsgProperties.protocolVersion = tempValue;
        } // else => server will return the last version it supports
    }
    else if (result)
    {
        result = false;
        *errorStatus = OpcUa_BadDecodingError;
    }

    // ReceiveBufferSize
    if (result)
    {
        // Read receive buffer size of CLIENT
        status = SOPC_UInt32_Read(&tempValue, helloMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            // Adapt send buffer size if needed
            if (scConnection->tcpMsgProperties.sendBufferSize > tempValue)
            {
                if (tempValue >= SOPC_TCP_UA_MIN_BUFFER_SIZE)
                {
                    scConnection->tcpMsgProperties.sendBufferSize = tempValue;
                }
                else
                {
                    result = false;
                    *errorStatus = OpcUa_BadInvalidArgument;
                }
            }
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadDecodingError;
        }
    }

    // SendBufferSize
    if (result)
    {
        // Read sending buffer size of CLIENT
        status = SOPC_UInt32_Read(&tempValue, helloMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            // Check size and adapt receive buffer size if needed
            if (scConnection->tcpMsgProperties.receiveBufferSize > tempValue)
            {
                if (tempValue >= SOPC_TCP_UA_MIN_BUFFER_SIZE)
                {
                    scConnection->tcpMsgProperties.receiveBufferSize = tempValue;
                }
                else
                {
                    result = false;
                    *errorStatus = OpcUa_BadInvalidArgument;
                }
            }
            // In other case do not change size since it should be configured with max size by default
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadDecodingError;
        }
    }

    // MaxMessageSize of CLIENT: response received by client => sent by server
    if (result)
    {
        status = SOPC_UInt32_Read(&tempValue, helloMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            if (tempValue != 0 && (scConnection->tcpMsgProperties.sendMaxMessageSize > tempValue ||
                                   scConnection->tcpMsgProperties.sendMaxMessageSize == 0))
            {
                scConnection->tcpMsgProperties.sendMaxMessageSize = tempValue;
            }
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadDecodingError;
        }
    }

    // MaxChunkCount of CLIENT: response received by client => sent by server
    if (result)
    {
        status = SOPC_UInt32_Read(&tempValue, helloMsgBuffer, 0);
        if (SOPC_STATUS_OK == status)
        {
            if (tempValue != 0 && (scConnection->tcpMsgProperties.sendMaxChunkCount > tempValue ||
                                   scConnection->tcpMsgProperties.sendMaxChunkCount == 0))
            {
                scConnection->tcpMsgProperties.sendMaxChunkCount = tempValue;
            }
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadDecodingError;
        }
    }

    // EndpointURL
    if (result)
    {
        status = SOPC_String_ReadWithLimitedLength(&url, SOPC_TCP_UA_MAX_URL_AND_REASON_LENGTH, helloMsgBuffer, 0);
        // Note: this parameter is normally used to forward to an endpoint sharing the same port
        //       but not in the same process.
        //       This is not supported by S2OPC secure channels layer, as consequence expected URL is only the one
        //       configured.
        if (SOPC_STATUS_OK == status)
        {
            int32_t compareValue;
            status = SOPC_String_AttachFromCstring(&epUrl, epConfig->endpointURL);
            if (SOPC_STATUS_OK == status)
            {
                status = SOPC_String_Compare(&epUrl, &url, true, &compareValue);
                if (SOPC_STATUS_OK == status)
                {
                    if (compareValue != 0)
                    {
                        SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                                 "Endpoint URL is not identical to requested URL : %s instead of %s",
                                                 epConfig->endpointURL, (char*) url.Data);
                    }
                }
            }
            if (SOPC_STATUS_OK != status)
            {
                result = false;
                *errorStatus = OpcUa_BadTcpInternalError;
            }
        }
        else if (SOPC_STATUS_WOULD_BLOCK == status)
        {
            result = false;
            *errorStatus = OpcUa_BadTcpEndpointUrlInvalid;
        }
        else
        {
            result = false;
            *errorStatus = OpcUa_BadDecodingError;
        }
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_TCP_NEGOTIATE;
    }

    SOPC_String_Clear(&epUrl);
    SOPC_String_Clear(&url);

    return result;
}

static bool SC_ServerTransition_TcpNegotiate_To_ScInit(SOPC_SecureConnection* scConnection,
                                                       uint32_t scConnectionIdx,
                                                       SOPC_Buffer* helloMsgBuffer,
                                                       SOPC_StatusCode* errorStatus)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(helloMsgBuffer != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_TCP_NEGOTIATE);
    SOPC_ASSERT(scConnection->isServerConnection);
    SOPC_ASSERT(NULL != errorStatus);

    // Write the Acknowledge message content

    // Reuse the contents of the received message buffer

    SOPC_Buffer* ackMsgBuffer = SOPC_Buffer_Create(SOPC_TCP_UA_ACK_MSG_LENGTH);

    if (ackMsgBuffer == NULL || SOPC_Buffer_SetPosition(helloMsgBuffer, 0) != SOPC_STATUS_OK ||
        SOPC_Buffer_CopyWithLength(ackMsgBuffer, helloMsgBuffer, SOPC_TCP_UA_HEADER_LENGTH) != SOPC_STATUS_OK)
    {
        SOPC_Buffer_Delete(ackMsgBuffer);
        *errorStatus = OpcUa_BadEncodingError;
        return false;
    }

    status = SOPC_Buffer_SetPosition(ackMsgBuffer, SOPC_TCP_UA_HEADER_LENGTH);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_Buffer_SetDataLength(ackMsgBuffer, SOPC_TCP_UA_HEADER_LENGTH);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.protocolVersion, ackMsgBuffer, 0);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.receiveBufferSize, ackMsgBuffer, 0);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.sendBufferSize, ackMsgBuffer, 0);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.receiveMaxMessageSize, ackMsgBuffer, 0);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_UInt32_Write(&scConnection->tcpMsgProperties.receiveMaxChunkCount, ackMsgBuffer, 0);
    }

    if (SOPC_STATUS_OK == status)
    {
        *errorStatus = SOPC_GoodGenericStatus;
        scConnection->state = SECURE_CONNECTION_STATE_SC_INIT;
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_ACK, scConnectionIdx, (uintptr_t) ackMsgBuffer, 0);
    }
    else
    {
        *errorStatus = OpcUa_BadEncodingError;
        SOPC_Buffer_Delete(ackMsgBuffer);
    }

    return status == SOPC_STATUS_OK;
}

static bool get_certificate_der(SOPC_CertificateList* cert, SOPC_Buffer** buffer)
{
    if (cert == NULL)
    {
        *buffer = NULL;
        return true;
    }

    uint8_t* cert_data = NULL;
    uint32_t cert_len = 0;
    SOPC_Buffer* cert_buffer = NULL;

    if (SOPC_KeyManager_Certificate_ToDER(cert, &cert_data, &cert_len) != SOPC_STATUS_OK)
    {
        return false;
    }

    cert_buffer = SOPC_Buffer_Attach(cert_data, cert_len);

    if (cert_buffer == NULL)
    {
        SOPC_Free(cert_data);
        return false;
    }

    *buffer = cert_buffer;
    return true;
}

static bool SC_ServerTransition_TcpReverseInit_To_TcpInit(SOPC_SecureConnection* scConnection, uint32_t scConnectionIdx)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_Buffer* msgBuffer = NULL;
    SOPC_Endpoint_Config* epConfig = SOPC_ToolkitServer_GetEndpointConfig(scConnection->serverEndpointConfigIdx);
    SOPC_ASSERT(NULL != epConfig);
    SOPC_ASSERT(NULL != epConfig->serverConfigPtr);
    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_TCP_REVERSE_INIT);
    SOPC_String urlOrURI;
    SOPC_String_Initialize(&urlOrURI);
    int32_t serverUriLen = epConfig->serverConfigPtr->serverDescription.ApplicationUri.Length;
    size_t serverEndpointUrlLen = strlen(epConfig->endpointURL);

    if (serverUriLen < SOPC_TCP_UA_MAX_URL_AND_REASON_LENGTH &&
        serverEndpointUrlLen < SOPC_TCP_UA_MAX_URL_AND_REASON_LENGTH)
    {
        // Create OPC UA TCP Reverse Hello message
        // Max size of buffer is message minimum size + URI and URL bytes length
        msgBuffer = SOPC_Buffer_Create(SOPC_TCP_UA_RHE_MIN_MSG_LENGTH + (uint32_t) serverUriLen +
                                       (uint32_t) serverEndpointUrlLen);
    }
    else
    {
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr RHE: serverURI length (%" PRIi32 ") or endpointURL length (%" PRIu32
                               ") >= 4096 for endpointCfgIdx=%" PRIu32 " not found",
                               serverUriLen, (uint32_t) serverEndpointUrlLen, scConnection->serverEndpointConfigIdx);
    }
    if (msgBuffer != NULL)
    {
        // Let size of the header for the chunk manager
        status = SOPC_Buffer_SetDataLength(msgBuffer, SOPC_TCP_UA_HEADER_LENGTH);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_Buffer_SetPosition(msgBuffer, SOPC_TCP_UA_HEADER_LENGTH);
        }
        // Encode Reverse Hello message body

        // Encode serverURI
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_String_Write(&epConfig->serverConfigPtr->serverDescription.ApplicationUri, msgBuffer, 0);
        }

        // Encode clientURL
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_String_AttachFromCstring(&urlOrURI, epConfig->endpointURL);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_String_Write(&urlOrURI, msgBuffer, 0);
            SOPC_String_Clear(&urlOrURI);
        }

        if (SOPC_STATUS_OK == status)
        {
            // The client can pause after ReverseHello (Part 6, 7.1.3), so the wait for Hello uses a dedicated timeout
            status = SC_Server_StartReverseWaitHelloTimer(scConnection, scConnectionIdx);
        }

        if (SOPC_STATUS_OK == status)
        {
            result = true;
        }
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_TCP_INIT;
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_RHE, scConnectionIdx, (uintptr_t) msgBuffer, 0);
    }
    else if (msgBuffer != NULL)
    {
        // Buffer will not be used anymore
        SOPC_Buffer_Delete(msgBuffer);
    }

    return result;
}

static bool SC_ServerTransition_ScInit_To_ScConnecting(SOPC_SecureConnection* scConnection,
                                                       SOPC_Buffer* opnReqMsgBuffer,
                                                       uint32_t* requestHandle,
                                                       OpcUa_RequestHeader** reqHeader,
                                                       SOPC_StatusCode* detailedErrorStatus,
                                                       SOPC_StatusCode* tcpErrorStatus)
{
    // Important note: errorStatus shall be one of the errors that can be sent with a OPC UA TCP error message (part4
    // Table 38)
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(opnReqMsgBuffer != NULL);
    SOPC_ASSERT(requestHandle != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_INIT);
    SOPC_ASSERT(scConnection->isServerConnection);
    SOPC_ASSERT(scConnection->serverAsymmSecuInfo.securityPolicyUri != NULL); // set by chunks manager
    SOPC_ASSERT(scConnection->serverAsymmSecuInfo.validSecurityModes != 0);   // set by chunks manager
    SOPC_ASSERT(NULL != tcpErrorStatus);
    SOPC_ASSERT(NULL != detailedErrorStatus);

    *detailedErrorStatus = SOPC_GoodGenericStatus;
    bool result = false;
    bool validSecurityRequested = false;
    SOPC_Endpoint_Config* epConfig = NULL;
    OpcUa_OpenSecureChannelRequest* opnReq = NULL;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    epConfig = SOPC_ToolkitServer_GetEndpointConfig(scConnection->serverEndpointConfigIdx);
    SOPC_ASSERT(epConfig != NULL);

    status = SOPC_DecodeMsg_HeaderOrBody(opnReqMsgBuffer, &OpcUa_RequestHeader_EncodeableType, (void**) reqHeader);
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ASSERT(*reqHeader != NULL);
        result = true;
    }

    if (result)
    {
        // TODO: check timeout ?
        *requestHandle = (*reqHeader)->RequestHandle;
    }
    if (result)
    {
        status = SOPC_DecodeMsg_HeaderOrBody(opnReqMsgBuffer, &OpcUa_OpenSecureChannelRequest_EncodeableType,
                                             (void**) &opnReq);
        if (SOPC_STATUS_OK != status)
        {
            result = false;
        }
    }
    if (result)

    {
        SOPC_ASSERT(opnReq != NULL);
        if (scConnection->tcpMsgProperties.protocolVersion != opnReq->ClientProtocolVersion)
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr OPN: different protocol version expected=%" PRIu32 " received=%" PRIu32
                                   " epCfgIdx=%" PRIu32 " scCfgIdx=%" PRIu32,
                                   scConnection->tcpMsgProperties.protocolVersion, opnReq->ClientProtocolVersion,
                                   scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);

            // Note: since property was already adapted to server on HEL, it shall be the same
            // OpcUa_BadProtocolVersionUnsupported; => not a TCP error message authorized error
            *detailedErrorStatus = OpcUa_BadProtocolVersionUnsupported;
            *tcpErrorStatus = OpcUa_BadTcpInternalError;
            result = false;
        }
        if (result && opnReq->RequestType != OpcUa_SecurityTokenRequestType_Issue)
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr OPN: invalid request type epCfgIdx=%" PRIu32 " scCfgIdx=%" PRIu32,
                                   scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
            // Cannot renew in SC_Init state
            *tcpErrorStatus = OpcUa_BadTcpSecureChannelUnknown;
            result = false;
        }

        // Check it is a valid security policy in endpoint security policy
        switch (opnReq->SecurityMode)
        {
        case OpcUa_MessageSecurityMode_None:
            validSecurityRequested =
                (scConnection->serverAsymmSecuInfo.validSecurityModes & SOPC_SECURITY_MODE_NONE_MASK) != 0;
            break;
        case OpcUa_MessageSecurityMode_Sign:
            validSecurityRequested =
                (scConnection->serverAsymmSecuInfo.validSecurityModes & SOPC_SECURITY_MODE_SIGN_MASK) != 0;
            break;
        case OpcUa_MessageSecurityMode_SignAndEncrypt:
            validSecurityRequested =
                (scConnection->serverAsymmSecuInfo.validSecurityModes & SOPC_SECURITY_MODE_SIGNANDENCRYPT_MASK) != 0;
            break;
        case OpcUa_MessageSecurityMode_Invalid:
        default:
            validSecurityRequested = false;
        }

        // Check the valid security mode requested is the one guessed based on asymmetric security header content
        if (!validSecurityRequested)
        {
            SOPC_Logger_TraceError(
                SOPC_LOG_MODULE_CLIENTSERVER,
                "ScStateMgr OPN: invalid security parameters requested=%u epCfgIdx=%" PRIu32 " scCfgIdx=%" PRIu32,
                opnReq->SecurityMode, scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
            result = false;
            // OpcUa_BadSecurityModeRejected; => not a TCP error message authorized error
            *detailedErrorStatus = OpcUa_BadSecurityModeRejected;
            *tcpErrorStatus = OpcUa_BadSecurityChecksFailed;
        }
        else if (!scConnection->serverAsymmSecuInfo.isSecureModeActive &&
                 opnReq->SecurityMode != OpcUa_MessageSecurityMode_None)
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr OPN: certificates expected epCfgIdx=%" PRIu32 " scCfgIdx=%" PRIu32,
                                   scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
            // Certificates were absent in asym. header and it is not compatible with the security mode requested
            *detailedErrorStatus = OpcUa_BadNoValidCertificates;
            *tcpErrorStatus = OpcUa_BadSecurityChecksFailed;
            result = false;
        }

        // Check RequestedLifetime parameter
        if (result)
        {
            if (opnReq->RequestedLifetime < SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME)
            {
                opnReq->RequestedLifetime = SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME;
            }
        }

        if (result)
        {
            if (opnReq->SecurityMode == OpcUa_MessageSecurityMode_None)
            {
                if (opnReq->ClientNonce.Length > 0)
                {
                    // Nonce unexpected
                    SOPC_Logger_TraceWarning(
                        SOPC_LOG_MODULE_CLIENTSERVER,
                        "ScStateMgr: Nonce unexpected in OPN req for None security mode epCfgIdx=%" PRIu32
                        " scCfgIdx=%" PRIu32,
                        scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
                }
            }
            else
            {
                SOPC_ASSERT(opnReq->SecurityMode == OpcUa_MessageSecurityMode_Sign ||
                            opnReq->SecurityMode == OpcUa_MessageSecurityMode_SignAndEncrypt);
                if (opnReq->ClientNonce.Length > 0)
                {
                    scConnection->clientNonce = SOPC_SecretBuffer_NewFromExposedBuffer(
                        opnReq->ClientNonce.Data, (uint32_t) opnReq->ClientNonce.Length);
                    if (NULL == scConnection->clientNonce)
                    {
                        *tcpErrorStatus = OpcUa_BadTcpInternalError;
                        result = false;
                    }
                }
                else
                {
                    // Nonce expected
                    SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                           "ScStateMgr OPN: unexpected Nonce length=0 epCfgIdx=%" PRIu32
                                           " scCfgIdx=%" PRIu32,
                                           scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
                    result = false;
                    *tcpErrorStatus = OpcUa_BadNonceInvalid;
                }
            }
        }

        SOPC_SecureChannel_Config* nconfig = SOPC_Calloc(1, sizeof(SOPC_SecureChannel_Config));
        SOPC_Buffer* cert_buffer = NULL;
        uint32_t idx = 0;

        if (nconfig == NULL || !get_certificate_der(scConnection->serverAsymmSecuInfo.clientCertificate, &cert_buffer))
        {
            result = false;
            *tcpErrorStatus = OpcUa_BadTcpInternalError;
        }

        if (result && NULL != cert_buffer)
        {
            status = SOPC_KeyCertPair_CreateCertHolderFromBytes(cert_buffer->length, cert_buffer->data,
                                                                &nconfig->peerAppCert);
            result = (SOPC_STATUS_OK == status);
        }
        if (result)
        {
            nconfig->isClientSc = false;
            nconfig->msgSecurityMode = opnReq->SecurityMode;
            nconfig->reqSecuPolicyUri = scConnection->serverAsymmSecuInfo.securityPolicyUri;
            nconfig->requestedLifetime = opnReq->RequestedLifetime;
            nconfig->url = epConfig->endpointURL;
            nconfig->clientPeerInfo = SOPC_strdup(scConnection->peerInfo);
            nconfig->clientAuditInfo = SOPC_strdup(scConnection->altClientAuditInfo);
            // Set maximum send message size
            nconfig->internalProtocolData = scConnection->tcpMsgProperties.sendMaxMessageSize;
            idx = SOPC_ToolkitServer_AddSecureChannelConfig(nconfig);
            result = (idx > 0);
        }

        if (result)
        {
            scConnection->secureChannelConfigIdx = idx;
            scConnection->clientCertificate = scConnection->serverAsymmSecuInfo.clientCertificate;
            scConnection->serverAsymmSecuInfo.clientCertificate = NULL;
        }

        if (!result && NULL != nconfig)
        {
            SOPC_KeyCertPair_Delete(&nconfig->peerAppCert);
            SOPC_Free(nconfig);
        }
        SOPC_Buffer_Delete(cert_buffer);
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTING;
        // Clear the temporary security info recorded by chunks manager (certificate moved to clientCertificate).
        // On failure keep it for the audit event: the caller closes the connection and SC_CloseConnection frees it.
        scConnection->serverAsymmSecuInfo.securityPolicyUri = NULL;
        scConnection->serverAsymmSecuInfo.validSecurityModes = 0;
        scConnection->serverAsymmSecuInfo.isSecureModeActive = false;
    }
    else
    {
        // If detailed error status not set, set same as tcp error status
        *detailedErrorStatus = SOPC_GoodGenericStatus == *detailedErrorStatus ? *tcpErrorStatus : *detailedErrorStatus;
    }

    SOPC_EncodeableObject_Delete(&OpcUa_OpenSecureChannelRequest_EncodeableType, (void**) &opnReq);

    return result;
}

static bool SC_Server_GenerateFreshSecureChannelAndTokenId(SOPC_SecureConnection* scConnection,
                                                           uint32_t* secureChannelId,
                                                           uint32_t* tokenId)
{
    SOPC_ASSERT(scConnection->isServerConnection);
    SOPC_ASSERT(secureChannelId != NULL);
    SOPC_ASSERT(tokenId != NULL);

    bool result = false;
    SOPC_SecureListener* scListener = &secureListenersArray[scConnection->serverEndpointConfigIdx];

    if (scListener->state == SECURE_LISTENER_STATE_OPENED || scListener->state == SECURE_LISTENER_STATE_INACTIVE)
    {
        // Randomize secure channel ids (table 26 part 6)
        uint32_t resultTokenId = 0;
        uint32_t resultSecureChannelId = 0;
        uint32_t newSecureChannelId = 0;
        uint32_t newTokenId = 0;
        uint32_t idx = 0;
        uint32_t connectionIdx = 0;
        bool occupiedScId = false;
        bool occupiedTokenId = false;
        uint8_t attempts = 5; // attempts to find a non conflicting secure Id
        while ((resultSecureChannelId == 0 || resultTokenId == 0) && attempts > 0)
        {
            SOPC_ReturnStatus localStatus = SOPC_STATUS_OK;
            attempts--;
            if (resultSecureChannelId == 0)
            {
                localStatus = SOPC_CryptoProvider_GenerateRandomID(scConnection->cryptoProvider, &newSecureChannelId);
            }
            if (resultTokenId == 0)
            {
                localStatus = SOPC_CryptoProvider_GenerateRandomID(scConnection->cryptoProvider, &newTokenId);
            }
            occupiedScId = false;
            occupiedTokenId = false;
            // A server cannot attribute 0 as secure channel id:
            //  not so clear but implied by 6.7.6 part 6: "may be 0 if the Message is an OPN"
            if (SOPC_STATUS_OK == localStatus && newSecureChannelId != 0 && newTokenId != 0)
            {
                // Check if other channels already use the random id in existing connections
                for (idx = 0; idx < SOPC_MAX_SOCKETS_CONNECTIONS && (!occupiedScId || !occupiedTokenId); idx++)
                {
                    if (scListener->isUsedConnectionIdxArray[idx])
                    {
                        connectionIdx = scListener->connectionIdxArray[idx];
                        if (secureConnectionsArray[connectionIdx].state != SECURE_CONNECTION_STATE_SC_CLOSED &&
                            secureConnectionsArray[connectionIdx].state != SECURE_CONNECTION_STATE_SC_CLOSING)
                        {
                            if (newSecureChannelId ==
                                secureConnectionsArray[connectionIdx].currentSecurityToken.secureChannelId)
                            {
                                // If same SC id we will have to generate a new one
                                occupiedScId = true;
                            }
                            if (newTokenId == secureConnectionsArray[connectionIdx].currentSecurityToken.tokenId)
                            {
                                // If same SC id we will have to generate a new one
                                occupiedTokenId = true;
                            }
                        }
                    }
                }
                if (!occupiedScId)
                {
                    // Id is not used by another channel in the endpoint:
                    resultSecureChannelId = newSecureChannelId;
                }
                if (!occupiedTokenId)
                {
                    // Id is not used by another channel in the endpoint:
                    resultTokenId = newTokenId;
                }
            }
        }
        if (resultSecureChannelId != 0 && resultTokenId != 0)
        {
            *secureChannelId = resultSecureChannelId;
            *tokenId = resultTokenId;
            result = true;
        }
    }
    return result;
}

// TODO: to be used for renew
static uint32_t SC_Server_GenerateFreshTokenId(SOPC_SecureConnection* scConnection)
{
    SOPC_ASSERT(scConnection->isServerConnection);

    uint32_t resultTokenId = 0;
    SOPC_SecureListener* scListener = &secureListenersArray[scConnection->serverEndpointConfigIdx];

    if (scListener->state == SECURE_LISTENER_STATE_OPENED || scListener->state == SECURE_LISTENER_STATE_INACTIVE)
    {
        // Randomize secure channel ids (table 50 part 6 revision 1.05.01)
        uint32_t newTokenId = 0;
        uint32_t idx = 0;
        uint32_t connectionIdx = 0;
        bool occupiedId = false;
        uint8_t attempts = 5; // attempts to find a non conflicting secure Id
        while (resultTokenId == 0 && attempts > 0)
        {
            attempts--;

            occupiedId = false;
            if (SOPC_CryptoProvider_GenerateRandomID(scConnection->cryptoProvider, &newTokenId) == SOPC_STATUS_OK &&
                newTokenId != 0)
            {
                // Check if other channels already use the random id in existing connections
                for (idx = 0; idx < SOPC_MAX_SOCKETS_CONNECTIONS && !occupiedId; idx++)
                {
                    if (scListener->isUsedConnectionIdxArray[idx])
                    {
                        connectionIdx = scListener->connectionIdxArray[idx];
                        if (secureConnectionsArray[connectionIdx].state != SECURE_CONNECTION_STATE_SC_CLOSED &&
                            secureConnectionsArray[connectionIdx].state != SECURE_CONNECTION_STATE_SC_CLOSING &&
                            newTokenId == secureConnectionsArray[connectionIdx].currentSecurityToken.tokenId)
                        {
                            // If same SC id we will have to generate a new one
                            occupiedId = true;
                        }
                    }
                }
                if (!occupiedId)
                {
                    // Id is not used by another channel in the endpoint:
                    resultTokenId = newTokenId;
                }
            }
        }
    }
    return resultTokenId;
}

static bool SC_ServerTransition_ScConnecting_To_ScConnected(SOPC_SecureConnection* scConnection,
                                                            uint32_t scConnectionIdx,
                                                            uint32_t requestId,
                                                            uint32_t requestHandle,
                                                            SOPC_StatusCode* detailedErrorStatus,
                                                            SOPC_StatusCode* tcpErrorStatus)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTING);
    SOPC_ASSERT(scConnection->isServerConnection);
    SOPC_ASSERT(scConnection->cryptoProvider != NULL);
    SOPC_ASSERT(NULL != detailedErrorStatus);
    SOPC_ASSERT(NULL != tcpErrorStatus);
    *detailedErrorStatus = SOPC_GoodGenericStatus;

    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    OpcUa_ResponseHeader respHeader;
    OpcUa_ResponseHeader_Initialize(&respHeader);
    OpcUa_OpenSecureChannelResponse opnResp;
    OpcUa_OpenSecureChannelResponse_Initialize(&opnResp);
    SOPC_Buffer* opnRespBuffer = NULL;
    SOPC_SecureChannel_Config* scConfig = NULL;
    const uint8_t* bytes = NULL;

    scConfig = SOPC_ToolkitServer_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    SOPC_ASSERT(scConfig != NULL);

    // Write the OPN response message
    opnRespBuffer = SOPC_Buffer_Create(scConnection->tcpMsgProperties.sendBufferSize);
    if (opnRespBuffer != NULL)
    {
        result = true;
    }
    else
    {
        *tcpErrorStatus = OpcUa_BadOutOfMemory;
    }
    // Note: do not let size of headers for chunks manager since it is not a fixed size

    // Generate security token parameters
    if (result)
    {
        // Define the security token
        result = SC_Server_GenerateFreshSecureChannelAndTokenId(scConnection,
                                                                &scConnection->currentSecurityToken.secureChannelId,
                                                                &scConnection->currentSecurityToken.tokenId);
        scConnection->currentSecurityToken.revisedLifetime = scConfig->requestedLifetime;
        scConnection->currentSecurityToken.createdAt = SOPC_Time_GetCurrentTimeUTC();
        scConnection->currentSecurityToken.lifetimeEndTimeRef = SOPC_TimeReference_AddMilliseconds(
            SOPC_TimeReference_GetCurrent(), scConnection->currentSecurityToken.revisedLifetime);
        scConnection->serverNewSecuTokenActive = true; // There is no precedent security token on establishment
    }

    // Fill response header

    if (result)
    {
        // Update secure channel id in config
        scConfig->secureChannelId = scConnection->currentSecurityToken.secureChannelId;
        // Fill the server nonce and generate key sets if applicable
        SOPC_SecretBuffer* serverNonce = NULL;
        if (scConfig->msgSecurityMode != OpcUa_MessageSecurityMode_None)
        {
            SOPC_ASSERT(scConnection->clientNonce != NULL);

            status = SOPC_CryptoProvider_GenerateSecureChannelNonce(scConnection->cryptoProvider, &serverNonce);

            if (SOPC_STATUS_OK == status)
            {
                result = SC_DeriveSymmetricKeySets(true, scConnection->cryptoProvider, scConnection->clientNonce,
                                                   serverNonce, &scConnection->currentSecuKeySets, tcpErrorStatus);

                if (!result && OpcUa_BadNonceInvalid == *tcpErrorStatus)
                {
                    // Nonce invalid : security issue shall not report detailed status code
                    SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                           "ScStateMgr: invalid Nonce in OPN request epCfgIdx=%" PRIu32
                                           " scCfgIdx=%" PRIu32,
                                           scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
                    *detailedErrorStatus = OpcUa_BadNonceInvalid;
                    *tcpErrorStatus = OpcUa_BadSecurityChecksFailed;
                }
            }
            else
            {
                *tcpErrorStatus = OpcUa_BadTcpInternalError;
                result = false;
            }

            if (result)
            {
                uint32_t length = SOPC_SecretBuffer_GetLength(serverNonce);
                if (length <= INT32_MAX)
                {
                    bytes = SOPC_SecretBuffer_Expose(serverNonce);
                    status = SOPC_ByteString_CopyFromBytes(&opnResp.ServerNonce, bytes, (int32_t) length);
                    if (SOPC_STATUS_OK != status)
                    {
                        result = false;
                        *tcpErrorStatus = OpcUa_BadOutOfMemory;
                    }
                }
                else
                {
                    result = false;
                    *tcpErrorStatus = OpcUa_BadTcpInternalError;
                }
            }

            SOPC_SecretBuffer_DeleteClear(serverNonce);
            SOPC_SecretBuffer_DeleteClear(scConnection->clientNonce);
            scConnection->clientNonce = NULL;
        }
    }
    else if (SOPC_GoodGenericStatus == *tcpErrorStatus)
    {
        *tcpErrorStatus = OpcUa_BadTcpInternalError;
    }

    if (result)
    {
        // Fill the rest

        respHeader.Timestamp = SOPC_Time_GetCurrentTimeUTC();
        respHeader.RequestHandle = requestHandle;

        opnResp.ServerProtocolVersion = scConnection->tcpMsgProperties.protocolVersion;
        opnResp.SecurityToken.ChannelId = scConnection->currentSecurityToken.secureChannelId;
        opnResp.SecurityToken.TokenId = scConnection->currentSecurityToken.tokenId;
        opnResp.SecurityToken.RevisedLifetime = scConnection->currentSecurityToken.revisedLifetime;
        opnResp.SecurityToken.CreatedAt = scConnection->currentSecurityToken.createdAt;

        // Encode the OPN message
        status = SOPC_EncodeMsg_Type_Header_Body(opnRespBuffer, &OpcUa_OpenSecureChannelResponse_EncodeableType,
                                                 &OpcUa_ResponseHeader_EncodeableType, (void*) &respHeader,
                                                 (void*) &opnResp);

        if (SOPC_STATUS_OK != status)
        {
            result = false;
            *tcpErrorStatus = OpcUa_BadEncodingError;
        }
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTED;
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_OPN, scConnectionIdx, (uintptr_t) opnRespBuffer,
                                                       requestId);
    }
    else
    {
        *detailedErrorStatus = SOPC_GoodGenericStatus == *detailedErrorStatus ? *tcpErrorStatus : *detailedErrorStatus;
        if (opnRespBuffer != NULL)
        {
            // Buffer will not be used anymore
            SOPC_Buffer_Delete(opnRespBuffer);
        }
    }

    OpcUa_ResponseHeader_Clear(&respHeader);
    OpcUa_OpenSecureChannelResponse_Clear(&opnResp);

    return result;
}

static bool SC_ServerTransition_ScConnected_To_ScConnectedRenew(SOPC_SecureConnection* scConnection,
                                                                SOPC_Buffer* opnReqMsgBuffer,
                                                                uint32_t* requestHandle,
                                                                uint32_t* requestedLifetime,
                                                                OpcUa_RequestHeader** reqHeader,
                                                                SOPC_StatusCode* errorStatus)
{
    // Important note: errorStatus shall be one of the errors that can be sent with a OPC UA TCP error message (part4
    // Table 38)
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(opnReqMsgBuffer != NULL);
    SOPC_ASSERT(requestHandle != NULL);
    SOPC_ASSERT(requestedLifetime != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED);
    SOPC_ASSERT(scConnection->isServerConnection);
    // Note: Chunks manager shall have checked it is the same secu policy and mode
    SOPC_ASSERT(NULL != errorStatus);

    bool result = false;
    SOPC_SecureChannel_Config* scConfig = NULL;
    OpcUa_OpenSecureChannelRequest* opnReq = NULL;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    scConfig = SOPC_ToolkitServer_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    SOPC_ASSERT(scConfig != NULL);

    status = SOPC_DecodeMsg_HeaderOrBody(opnReqMsgBuffer, &OpcUa_RequestHeader_EncodeableType, (void**) reqHeader);
    if (SOPC_STATUS_OK == status)
    {
        SOPC_ASSERT(*reqHeader != NULL);
        result = true;
    }

    if (result)
    {
        // TODO: check timestamp + timeout ?
        *requestHandle = (*reqHeader)->RequestHandle;
    }

    if (result)
    {
        status = SOPC_DecodeMsg_HeaderOrBody(opnReqMsgBuffer, &OpcUa_OpenSecureChannelRequest_EncodeableType,
                                             (void**) &opnReq);
        if (SOPC_STATUS_OK != status)
        {
            result = false;
        }
    }
    if (result)
    {
        SOPC_ASSERT(opnReq != NULL);
        if (scConnection->tcpMsgProperties.protocolVersion != opnReq->ClientProtocolVersion)
        {
            // Different protocol version provided on RENEW
            *errorStatus = OpcUa_BadProtocolVersionUnsupported;
            result = false;
        }
        if (result && opnReq->RequestType != OpcUa_SecurityTokenRequestType_Renew)
        {
            // Cannot Issue in CONNECTED state
            *errorStatus = OpcUa_BadSecurityChecksFailed;
            result = false;
        }

        if (result && opnReq->SecurityMode != scConfig->msgSecurityMode)
        {
            // Different security mode provided on RENEW
            *errorStatus = OpcUa_BadSecurityModeRejected;
            result = false;
        }

        if (result)
        {
            // Note: the revised lifetime is not updated in SC configuration for RENEW
            if (opnReq->RequestedLifetime < SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME)
            {
                *requestedLifetime = SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME;
            }
            else
            {
                *requestedLifetime = opnReq->RequestedLifetime;
            }
        }

        if (result)
        {
            // Check security mode is the same as the original one
            if (scConfig->msgSecurityMode == OpcUa_MessageSecurityMode_None)
            {
                if (opnReq->ClientNonce.Length > 0)
                {
                    // Nonce unexpected
                    SOPC_Logger_TraceWarning(
                        SOPC_LOG_MODULE_CLIENTSERVER,
                        "ScStateMgr: Nonce unexpected in OPN req for None security mode epCfgIdx=%" PRIu32
                        " scCfgIdx=%" PRIu32,
                        scConnection->serverEndpointConfigIdx, scConnection->secureChannelConfigIdx);
                }
            }
            else
            {
                SOPC_ASSERT(scConfig->msgSecurityMode == OpcUa_MessageSecurityMode_Sign ||
                            scConfig->msgSecurityMode == OpcUa_MessageSecurityMode_SignAndEncrypt);
                if (opnReq->ClientNonce.Length > 0)
                {
                    scConnection->clientNonce = SOPC_SecretBuffer_NewFromExposedBuffer(
                        opnReq->ClientNonce.Data, (uint32_t) opnReq->ClientNonce.Length);
                    if (NULL == scConnection->clientNonce)
                    {
                        *errorStatus = OpcUa_BadNonceInvalid;
                        result = false;
                    }
                }
                else
                {
                    // Nonce expected
                    result = false;
                    *errorStatus = OpcUa_BadNonceInvalid;
                }
            }
        }
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW;
    }

    SOPC_EncodeableObject_Delete(&OpcUa_OpenSecureChannelRequest_EncodeableType, (void**) &opnReq);

    return result;
}

static bool SC_ServerTransition_ScConnectedRenew_To_ScConnected(SOPC_SecureConnection* scConnection,
                                                                uint32_t scConnectionIdx,
                                                                uint32_t requestId,
                                                                uint32_t requestHandle,
                                                                uint32_t requestedLifetime,
                                                                SOPC_StatusCode* errorStatus)
{
    SOPC_ASSERT(scConnection != NULL);
    SOPC_ASSERT(scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW);
    SOPC_ASSERT(scConnection->isServerConnection);
    SOPC_ASSERT(NULL != errorStatus);

    bool result = false;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    OpcUa_ResponseHeader respHeader;
    OpcUa_ResponseHeader_Initialize(&respHeader);
    OpcUa_OpenSecureChannelResponse opnResp;
    OpcUa_OpenSecureChannelResponse_Initialize(&opnResp);
    SOPC_Buffer* opnRespBuffer = NULL;
    SOPC_SecureChannel_Config* scConfig = NULL;
    SOPC_SecureConnection_SecurityToken newSecuToken;
    SOPC_SC_SecurityKeySets newSecuKeySets;
    const uint8_t* bytes = NULL;

    memset(&newSecuKeySets, 0, sizeof(SOPC_SC_SecurityKeySets));
    memset(&newSecuToken, 0, sizeof(SOPC_SecureConnection_SecurityToken));

    scConfig = SOPC_ToolkitServer_GetSecureChannelConfig(scConnection->secureChannelConfigIdx);
    SOPC_ASSERT(scConfig != NULL);

    // Write the OPN request message
    opnRespBuffer = SOPC_Buffer_Create(scConnection->tcpMsgProperties.sendBufferSize);
    result = opnRespBuffer != NULL;

    // Generate security token parameters
    if (result)
    {
        newSecuToken.tokenId = SC_Server_GenerateFreshTokenId(scConnection);
        result = newSecuToken.tokenId != 0;

        if (result)
        {
            newSecuToken.secureChannelId = scConnection->currentSecurityToken.secureChannelId;
            newSecuToken.revisedLifetime = requestedLifetime;
            newSecuToken.createdAt = SOPC_Time_GetCurrentTimeUTC();
            newSecuToken.lifetimeEndTimeRef =
                SOPC_TimeReference_AddMilliseconds(SOPC_TimeReference_GetCurrent(), newSecuToken.revisedLifetime);
        }
    }
    else
    {
        *errorStatus = OpcUa_BadOutOfMemory;
    }

    // Fill response header

    if (result)
    {
        // Fill the server nonce and generate key sets if applicable
        if (scConfig->msgSecurityMode != OpcUa_MessageSecurityMode_None)
        {
            SOPC_SecretBuffer* serverNonce = NULL;
            SOPC_ASSERT(scConnection->clientNonce != NULL);

            status = SOPC_CryptoProvider_GenerateSecureChannelNonce(scConnection->cryptoProvider, &serverNonce);
            result = SOPC_STATUS_OK == status;

            if (result)
            {
                result = SC_DeriveSymmetricKeySets(true, scConnection->cryptoProvider, scConnection->clientNonce,
                                                   serverNonce, &newSecuKeySets, errorStatus);
            }
            else
            {
                *errorStatus = OpcUa_BadTcpInternalError;
            }

            if (result)
            {
                uint32_t length = SOPC_SecretBuffer_GetLength(serverNonce);
                result = length <= INT32_MAX;

                if (result)
                {
                    bytes = SOPC_SecretBuffer_Expose(serverNonce);
                    status = SOPC_ByteString_CopyFromBytes(&opnResp.ServerNonce, bytes, (int32_t) length);
                    if (SOPC_STATUS_OK != status)
                    {
                        result = false;
                        *errorStatus = OpcUa_BadOutOfMemory;
                    }
                }
                else
                {
                    *errorStatus = OpcUa_BadTcpInternalError;
                }
            }

            SOPC_SecretBuffer_DeleteClear(serverNonce);
            SOPC_SecretBuffer_DeleteClear(scConnection->clientNonce);
            scConnection->clientNonce = NULL;
        }
    }

    if (result)
    {
        respHeader.Timestamp = SOPC_Time_GetCurrentTimeUTC();
        respHeader.RequestHandle = requestHandle;

        opnResp.ServerProtocolVersion = scConnection->tcpMsgProperties.protocolVersion;
        opnResp.SecurityToken.ChannelId = newSecuToken.secureChannelId;
        opnResp.SecurityToken.TokenId = newSecuToken.tokenId;
        opnResp.SecurityToken.RevisedLifetime = newSecuToken.revisedLifetime;
        opnResp.SecurityToken.CreatedAt = newSecuToken.createdAt;

        // Encode the OPN message
        status = SOPC_EncodeMsg_Type_Header_Body(opnRespBuffer, &OpcUa_OpenSecureChannelResponse_EncodeableType,
                                                 &OpcUa_ResponseHeader_EncodeableType, (void*) &respHeader,
                                                 (void*) &opnResp);
        if (SOPC_STATUS_OK != status)
        {
            result = false;
            *errorStatus = OpcUa_BadEncodingError;
        }
    }

    if (result)
    {
        scConnection->state = SECURE_CONNECTION_STATE_SC_CONNECTED;
        // copy current security token in precedent and new in current
        SOPC_KeySet_Delete(scConnection->precedentSecuKeySets.receiverKeySet);
        SOPC_KeySet_Delete(scConnection->precedentSecuKeySets.senderKeySet);
        scConnection->precedentSecurityToken = scConnection->currentSecurityToken;
        scConnection->precedentSecuKeySets = scConnection->currentSecuKeySets;
        scConnection->currentSecurityToken = newSecuToken;
        scConnection->currentSecuKeySets = newSecuKeySets;
        // Precedent security token will remain active until expiration or recetion of client message with new token
        scConnection->serverNewSecuTokenActive = false;
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_OPN, scConnectionIdx, (uintptr_t) opnRespBuffer,
                                                       requestId);
    }
    else
    {
        // Buffer will not be used anymore
        SOPC_Buffer_Delete(opnRespBuffer);
        SOPC_KeySet_Delete(newSecuKeySets.receiverKeySet);
        SOPC_KeySet_Delete(newSecuKeySets.senderKeySet);
    }

    OpcUa_ResponseHeader_Clear(&respHeader);
    OpcUa_OpenSecureChannelResponse_Clear(&opnResp);

    return result;
}

static bool sc_init_key_and_certs(SOPC_SecureConnection* sc)
{
    SOPC_KeyCertPair* keyCertPair = NULL;
    SOPC_CertHolder* peer_cert_data = NULL;

    if (sc->isServerConnection)
    {
        SOPC_Endpoint_Config* epConfig = SOPC_ToolkitServer_GetEndpointConfig(sc->serverEndpointConfigIdx);
        SOPC_ASSERT(epConfig != NULL);
        keyCertPair = epConfig->serverConfigPtr->serverKeyCertPair;
    }
    else
    {
        SOPC_SecureChannel_Config* scConfig = SOPC_ToolkitClient_GetSecureChannelConfig(sc->secureChannelConfigIdx);
        SOPC_ASSERT(scConfig != NULL);
        SOPC_ASSERT(scConfig->clientConfigPtr != NULL);
        keyCertPair = scConfig->clientConfigPtr->clientKeyCertPair;
        peer_cert_data = scConfig->peerAppCert;
    }

    if (keyCertPair == NULL)
    {
        return true;
    }

    SOPC_CertificateList** cert = sc->isServerConnection ? &sc->serverCertificate : &sc->clientCertificate;

    if (SOPC_KeyCertPair_GetKeyCopy(keyCertPair, &sc->privateKey) != SOPC_STATUS_OK ||
        SOPC_KeyCertPair_GetCertCopy(keyCertPair, cert) != SOPC_STATUS_OK ||
        (peer_cert_data != NULL &&
         SOPC_KeyCertPair_GetCertCopy(peer_cert_data, &sc->serverCertificate) != SOPC_STATUS_OK))
    {
        SOPC_KeyManager_AsymmetricKey_Free(sc->privateKey);
        sc->privateKey = NULL;

        SOPC_KeyManager_Certificate_Free(*cert);
        *cert = NULL;

        if (peer_cert_data != NULL)
        {
            SOPC_KeyManager_Certificate_Free(sc->serverCertificate);
            sc->serverCertificate = NULL;
        }

        return false;
    }

    return true;
}

static bool initServerSC(uint32_t socketIndex,
                         uint32_t serverEndpointConfigIdx,
                         bool reverseConn,
                         uint16_t reverseConnIdx,
                         uint32_t* connIdx,
                         char* peerInfo)
{
    bool result = SC_InitNewConnection(connIdx, peerInfo);
    if (!result)
    {
        SOPC_Free(peerInfo);
        return false;
    }

    SOPC_SecureConnection* scConnection = SC_GetConnection(*connIdx);
    SOPC_ASSERT(scConnection != NULL);

    // record if the connection is in reverse mode and index
    scConnection->isReverseConnection = reverseConn;
    scConnection->serverReverseConnIdx = reverseConnIdx;
    // set the socket index associated
    scConnection->socketIndex = socketIndex;
    // record the endpoint description configuration
    scConnection->serverEndpointConfigIdx = serverEndpointConfigIdx;
    // set connection as a server side connection
    scConnection->isServerConnection = true;

    result = sc_init_key_and_certs(scConnection);
    if (result)
    {
        // Activate SC connection timeout (server side)
        SOPC_ReturnStatus status = SC_StartConnectionEstablishTimer(scConnection, *connIdx);
        result = (SOPC_STATUS_OK == status);
    }

    if (!result)
    {
        // Reset connection state to closed, socket closure is managed by caller (keep socketFailure=true here)
        SC_CloseConnection(*connIdx, true);
    }

    return result;
}

static void onClientSideOpen(SOPC_SecureConnection* scConnection, uint32_t scIdx, SOPC_Buffer* msg)
{
    SOPC_ASSERT(!scConnection->isServerConnection);

    // CLIENT SIDE: OPN response for new SC or for renew
    // SC (symmetric keys)
    // Check the OPC UA msg is an OPN resp

    if (scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTING &&
        scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
    {
        // Error case: close the connection
        // Note: it is not really a security check that failed but in case the SC connection is not
        // established yet,
        //       it is the error to send. It can be changed to more precise errors by checking again the
        //       state (CONNECTED* allows precise error).
        SC_CloseSecureConnection(scConnection, scIdx, false, false, OpcUa_BadSecurityChecksFailed,
                                 "Invalid state to receive an OPN request", NULL);
        return;
    }

    if (!SC_ReadAndCheckOpcUaMessageType(&OpcUa_OpenSecureChannelResponse_EncodeableType, (SOPC_Buffer*) msg))
    {
        SC_CloseSecureConnection(scConnection, scIdx, false, false, OpcUa_BadRequestNotAllowed,
                                 "Unexpected OpenSecureChannel request received by client", NULL);
        return;
    }

    SOPC_StatusCode status = SOPC_GoodGenericStatus;

    if (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTING)
    {
        // transition: Connecting => Connected
        if (!SC_ClientTransition_ScConnecting_To_ScConnected(scConnection, scIdx, (SOPC_Buffer*) msg, &status))
        {
            // Ensure we set an error status if the transition to Connected state fails
            status = (status == SOPC_GoodGenericStatus ? OpcUa_BadTcpInternalError : status);

            SC_CloseSecureConnection(scConnection, scIdx, false, false, status,
                                     "Failure during OpenSecureChannel response treatment", NULL);
            return;
        }

        // De-activate SC connection timeout (client side)
        SOPC_EventTimer_Cancel(scConnection->connectionTimeoutTimerId);
        scConnection->connectionTimeoutTimerId = 0;

        if (scConnection->isReverseConnection)
        {
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_REVERSE_CONNECTED, scIdx,
                                   (uintptr_t) scConnection->secureChannelConfigIdx,
                                   (uintptr_t) scConnection->serverReverseConnIdx);
        }
        else
        {
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_CONNECTED, scIdx, (uintptr_t) NULL,
                                   scConnection->secureChannelConfigIdx);
        }
        return;
    }
    else if (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
    {
        // transition: Connected_Renew => Connected
        if (!SC_ClientTransition_ScConnectedRenew_To_ScConnected(scConnection, scIdx, (SOPC_Buffer*) msg, &status))
        {
            // Ensure we set an error status if the transition to Connected state fails
            status = (status == SOPC_GoodGenericStatus ? OpcUa_BadTcpInternalError : status);

            // Manage renew failure ? => nothing can be done since secu token will be expire
            SC_CloseSecureConnection(scConnection, scIdx, false, false, status,
                                     "Failure during OpenSecureChannel RENEW response treatment", NULL);
            return;
        }

        return;
    }

    SOPC_ASSERT(false);
}

static void onServerSideOpen(SOPC_SecureConnection* scConnection, uint32_t scIdx, SOPC_Buffer* msg, uint32_t requestId)
{
    SOPC_ASSERT(scConnection->isServerConnection);

    // SERVER SIDE: OPN request for new SC or for renew SC (symmetric keys)
    // Check the OPC UA msg is an OPN req

    if (scConnection->state != SECURE_CONNECTION_STATE_SC_INIT &&
        scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED)
    {
        // Error case: close the connection
        // Note: it is not really a security check that failed but in case the SC connection is not
        // established yet,
        //       it is the error to send. It can be changed to more precise errors by checking again the
        //       state (CONNECTED* allows precise error).
        SC_CloseSecureConnection(scConnection, scIdx, false, false, OpcUa_BadSecurityChecksFailed,
                                 "Invalid state to receive an OPN request", NULL);
        return;
    }

    if (!SC_ReadAndCheckOpcUaMessageType(&OpcUa_OpenSecureChannelRequest_EncodeableType, (SOPC_Buffer*) msg))
    {
        // OPC UA message type is unexpected: close the connection
        // Note: it is not really a security check that failed but it is the generic error to send in
        // the current state
        SC_CloseSecureConnection(scConnection, scIdx, false, false, OpcUa_BadSecurityChecksFailed,
                                 "TCP UA OPN message content is not the one expected (wrong type: "
                                 "request/response or message type)",
                                 NULL);
        return;
    }

    if (scConnection->state == SECURE_CONNECTION_STATE_SC_INIT)
    {
        SOPC_StatusCode detailedStatus = SOPC_GoodGenericStatus;
        SOPC_StatusCode tcpStatus = SOPC_GoodGenericStatus;
        uint32_t requestHandle = 0;
        OpcUa_RequestHeader* reqHeader = NULL;

        if (!SC_ServerTransition_ScInit_To_ScConnecting(scConnection, msg, &requestHandle, &reqHeader, &detailedStatus,
                                                        &tcpStatus) ||
            !SC_ServerTransition_ScConnecting_To_ScConnected(scConnection, scIdx, requestId, requestHandle,
                                                             &detailedStatus, &tcpStatus))
        {
            // Ensure we set an error status if the transition to Connected state fails
            tcpStatus = (tcpStatus == SOPC_GoodGenericStatus ? OpcUa_BadTcpInternalError : tcpStatus);

            SOPC_Audit_TriggerEvent_OpenSecuredChannel("Invalid state to receive an OPN request", detailedStatus,
                                                       reqHeader, scConnection, false, NULL);

            SC_CloseSecureConnection(scConnection, scIdx, false, false, tcpStatus,
                                     "Failure during new OpenSecureChannel request treatment", reqHeader);
            return;
        }

        // De-activate SC connection timeout (server side)
        SOPC_EventTimer_Cancel(scConnection->connectionTimeoutTimerId);
        scConnection->connectionTimeoutTimerId = 0;

        SOPC_Audit_TriggerEvent_OpenSecuredChannel("OPN request successful", SOPC_GoodGenericStatus, reqHeader,
                                                   scConnection, false, NULL);
        SOPC_EventHandler_Post(secureChannelsEventHandler, EP_CONNECTED, scConnection->serverEndpointConfigIdx,
                               (uintptr_t) scConnection->secureChannelConfigIdx, scIdx);

        // For ReverseConnection, from part 6 v1.05.01 §7.1.3
        // When a SecureChannel is established, the Server shall immediately create a new socket
        // and sends a new ReverseHello
        if (scConnection->isReverseConnection)
        {
            // Generate SC_REVERSE_CONNECT events for connection state manager
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_REVERSE_CONNECT,
                                                           scConnection->serverEndpointConfigIdx, (uintptr_t) NULL,
                                                           (uintptr_t) scConnection->serverReverseConnIdx);
        }
        SOPC_EncodeableObject_Delete(&OpcUa_RequestHeader_EncodeableType, (void**) &reqHeader);
        return;
    }
    else if (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED)
    {
        SOPC_StatusCode status = SOPC_GoodGenericStatus;
        uint32_t requestHandle;
        uint32_t requestedLifetime;
        OpcUa_RequestHeader* reqHeader = NULL;

        // transition: Connected => ConnectedRenew
        if (!SC_ServerTransition_ScConnected_To_ScConnectedRenew(scConnection, msg, &requestHandle, &requestedLifetime,
                                                                 &reqHeader, &status) ||
            !SC_ServerTransition_ScConnectedRenew_To_ScConnected(scConnection, scIdx, requestId, requestHandle,
                                                                 requestedLifetime, &status))
        {
            // The OpenSecureChannel Service shall generate an audit Event of type AuditOpenSecureChannelEventType [...]
            // for the requestType RENEW are only created if the renew fails.
            SOPC_Audit_TriggerEvent_OpenSecuredChannel("Invalid state to receive an OPN request", status, reqHeader,
                                                       scConnection, false, NULL);
            // Ensure we set an error status if the transition to Connected state fails
            status = (status == SOPC_GoodGenericStatus ? OpcUa_BadTcpInternalError : status);

            // TODO: send a service fault ?
            SC_CloseSecureConnection(scConnection, scIdx, false, false, status,
                                     "Failure during renew OpenSecureChannel request treatment", reqHeader);
        }
        else
        {
            SOPC_EncodeableObject_Delete(&OpcUa_RequestHeader_EncodeableType, (void**) &reqHeader);
        }
        return;
    }

    SOPC_ASSERT(false);
}

void SOPC_SecureConnectionStateMgr_OnInternalEvent(SOPC_SecureChannels_InternalEvent event,
                                                   uint32_t eltId,
                                                   uintptr_t params,
                                                   uintptr_t auxParam)
{
    SOPC_Endpoint_Config* epConfig = NULL;
    SOPC_SecureConnection* scConnection = NULL;
    SOPC_Buffer* buffer = NULL;
    SOPC_StatusCode errorStatus;
    char* errorReason = NULL;
    SOPC_ReturnStatus status = SOPC_STATUS_NOK;
    uint32_t connectionIdx = 0;
    char* serverURI = NULL;
    char* serverURL = NULL;
    bool result = false;
    bool timerRestarted = true;

    switch (event)
    {
    /* SC listener manager -> SC connection manager */
    case INT_EP_SC_CREATE:
    {
        /* id = endpoint description configuration index,
           params = (char*) "<IP>:<PORT>-" peer info when available (or NULL) <br/>
           auxParam = socket index */

        SOPC_ASSERT(auxParam <= UINT32_MAX);
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_EP_SC_CREATE epCfgIdx=%" PRIu32 " socketIdx=%" PRIuPTR, eltId,
                               auxParam);

        result = initServerSC((uint32_t) auxParam, eltId, false, 0, &connectionIdx, (char*) params);
        if (result)
        {
            // notify socket that connection is accepted
            SOPC_Sockets_EnqueueEvent(SOCKET_ACCEPTED_CONNECTION, (uint32_t) auxParam, (uintptr_t) NULL, connectionIdx);
            // notify secure listener that connection is accepted
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_CREATED, eltId, (uintptr_t) NULL, connectionIdx);
        }
        else
        {
            // Error case: request to close the socket newly created
            //             / nothing to send to SC listener state manager (no record of new connection in it for
            //             now)
            SOPC_Sockets_EnqueueEvent(SOCKET_CLOSE, (uint32_t) auxParam, (uintptr_t) NULL, 0);
            SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                     "ScStateMgr: INT_EP_SC_CREATE failed (no more SCs available) epCfgIdx=%" PRIu32
                                     " socketIdx=%" PRIuPTR,
                                     eltId, auxParam);
        }
        break;
    }
    case INT_EP_SC_REVERSE_CONNECT:
        /* id = endpoint description configuration index,
           auxParam = client to connect configuration index in endpoint config */

        SOPC_ASSERT(auxParam <= UINT8_MAX);
        SOPC_Logger_TraceDebug(
            SOPC_LOG_MODULE_CLIENTSERVER,
            "ScStateMgr: INT_EP_SC_REVERSE_CONNECT epCfgIdx=%" PRIu32 " clientToConnectIdx=%" PRIuPTR, eltId, auxParam);

        // Retrieve EP configuration
        epConfig = SOPC_ToolkitServer_GetEndpointConfig(eltId);
        if (epConfig != NULL && SECURE_LISTENER_STATE_CLOSED != secureListenersArray[eltId].state &&
            epConfig->nbClientsToConnect > auxParam)
        {
            // Note: we do not know the socket index yet, it will be set by
            // SC_ServerTransition_TcpReverserInit_To_TcpInit after SOCKET_CONNECTION
            result = initServerSC(0, eltId, true, (uint16_t) auxParam, &connectionIdx,
                                  SOPC_strdup(epConfig->clientsToConnect[auxParam].clientEndpointURL));
            if (result)
            {
                scConnection = SC_GetConnection(connectionIdx);
                SOPC_ASSERT(NULL != scConnection);
                // Change initial state for a reverse init
                scConnection->state = SECURE_CONNECTION_STATE_TCP_REVERSE_INIT;
                // URL is not modified but API cannot allow to keep const qualifier: cast to const on treatment
                SOPC_Sockets_EnqueueEvent(
                    SOCKET_CREATE_CONNECTION, connectionIdx,
                    (uintptr_t) SOPC_strdup(epConfig->clientsToConnect[auxParam].clientEndpointURL), 0);
            }
            else
            {
                SOPC_Logger_TraceError(
                    SOPC_LOG_MODULE_CLIENTSERVER,
                    "ScStateMgr: INT_EP_SC_REVERSE_CONNECT failed (no more SCs available) epCfgIdx=%" PRIu32
                    " clientToConnectIdx=%" PRIuPTR,
                    eltId, auxParam);
            }
        }
        break;

    /* OPC UA chunks message manager -> SC connection manager */
    case INT_SC_RCV_HEL:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: INT_SC_RCV_HEL scIdx=%" PRIu32, eltId);

        buffer = (void*) params;
        scConnection = SC_GetConnection(eltId);
        errorStatus = SOPC_GoodGenericStatus;

        if (scConnection == NULL)
        {
            // Jump to the end of the if
        }
        else if (scConnection->state != SECURE_CONNECTION_STATE_TCP_INIT || !scConnection->isServerConnection)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpMessageTypeInvalid,
                                     "Hello message received not expected", NULL);
        }
        else
        {
            if (scConnection->isReverseConnection)
            {
                timerRestarted = SC_ReverseRestartEstablishTimer(scConnection, eltId);
            }

            if (!timerRestarted)
            {
                SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpInternalError,
                                         "Error on HELLO message treatment", NULL);
            }
            else if (!SC_ServerTransition_TcpInit_To_TcpNegotiate(scConnection, buffer, &errorStatus) ||
                     !SC_ServerTransition_TcpNegotiate_To_ScInit(scConnection, eltId, buffer, &errorStatus))
            {
                SC_CloseSecureConnection(scConnection, eltId, false, false, errorStatus,
                                         "Error on HELLO message treatment", NULL);
            }
        }

        SOPC_Buffer_Delete(buffer);

        break;
    }
    case INT_SC_RCV_RHE:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: INT_SC_RCV_RHE scIdx=%" PRIu32, eltId);

        buffer = (void*) params;
        scConnection = SC_GetConnection(eltId);
        errorStatus = SOPC_GoodGenericStatus;

        if (scConnection == NULL)
        {
            // Jump to the end of the if
        }
        else if (scConnection->state != SECURE_CONNECTION_STATE_TCP_REVERSE_TOKEN || scConnection->isServerConnection)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpMessageTypeInvalid,
                                     "ReverseHello message received not expected", NULL);
        }
        else if (!SC_ClientPrepareTransition_TcpReverseInit_To_TcpInit(buffer, &serverURI, &serverURL))
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, errorStatus,
                                     "Error on ReverseHello message treatment", NULL);
        }
        else
        {
            // notify secure listener that connection is accepted (as next since timer deactivated in listener)
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_RHE_DECODED, eltId, (uintptr_t) serverURI,
                                                           (uintptr_t) serverURL);
        }
        // Note: check serverURI compared to connection configuration ? (not defined in configuration for now)
        SOPC_Buffer_Delete(buffer);

        break;
    case INT_SC_RCV_RHE_TRANSITION:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: INT_SC_RCV_RHE_TRANSITION scIdx=%" PRIu32,
                               eltId);

        scConnection = SC_GetConnection(eltId);
        errorStatus = SOPC_GoodGenericStatus;

        if (scConnection == NULL)
        {
            // Jump to the end of the if
        }
        else if (scConnection->state != SECURE_CONNECTION_STATE_TCP_REVERSE_INIT || scConnection->isServerConnection)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpMessageTypeInvalid,
                                     "ReverseHello message received not expected", NULL);
        }
        else if (!SC_ReverseRestartEstablishTimer(scConnection, eltId))
        {
            // The establishment timer could not be restarted on this connection index
            // (its content comes from the waiting connection, whose index is released)
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpInternalError,
                                     "SecureConnection: establishment timer failure on INT_SC_RCV_RHE_TRANSITION",
                                     NULL);
        }
        else
        {
            // Do REVERSE_INIT -> INIT transition now we found a secure connection to use
            scConnection->state = SECURE_CONNECTION_STATE_TCP_INIT;
            // Do INIT -> NEGOTIATE transition
            result = SC_ClientTransition_TcpInit_To_TcpNegotiate(scConnection, eltId);
            if (!result)
            {
                // Error case: close the secure connection if invalid state or unexpected error.
                //  (client case only on SOCKET_CONNECTION event)
                SC_CloseSecureConnection(scConnection, eltId, false, false, 0,
                                         "SecureConnection: closed on INT_SC_RCV_RHE_TRANSITION", NULL);
            }
        }

        break;
    case INT_SC_RCV_ACK:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: INT_SC_RCV_ACK scIdx=%" PRIu32, eltId);

        buffer = (void*) params;
        scConnection = SC_GetConnection(eltId);

        if (scConnection == NULL)
        {
            // Jump to the end of the if
        }
        else if (scConnection->state != SECURE_CONNECTION_STATE_TCP_NEGOTIATE || scConnection->isServerConnection)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpMessageTypeInvalid,
                                     "Unexpected Hello message received", NULL);
        }
        else if (!SC_ClientTransition_TcpNegotiate_To_ScInit(scConnection, buffer) ||
                 !SC_ClientTransition_ScInit_To_ScConnecting(scConnection, eltId))
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadInvalidArgument,
                                     "Invalid Hello message received", NULL);
        }

        SOPC_Buffer_Delete(buffer);

        break;
    }
    case INT_SC_RCV_OPN:
    {
        buffer = (void*) params;

        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_RCV_OPN scIdx=%" PRIu32 " reqId=%" PRIuPTR, eltId, auxParam);

        scConnection = SC_GetConnection(eltId);

        if (scConnection == NULL)
        {
            SOPC_Buffer_Delete(buffer);
            return;
        }

        if (scConnection->isServerConnection)
        {
            SOPC_ASSERT(auxParam <= UINT32_MAX);
            onServerSideOpen(scConnection, eltId, buffer, (uint32_t) auxParam);
        }
        else
        {
            onClientSideOpen(scConnection, eltId, buffer);
        }

        SOPC_Buffer_Delete(buffer);

        break;
    }
    case INT_SC_RCV_CLO:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_RCV_CLO scIdx=%" PRIu32 " reqId=%" PRIuPTR, eltId, auxParam);

        scConnection = SC_GetConnection(eltId);
        buffer = (void*) params;

        if (scConnection != NULL)
        {
            if ((scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                 scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW) &&
                scConnection->isServerConnection)
            {
                // SERVER side
                if (SC_ReadAndCheckOpcUaMessageType(&OpcUa_CloseSecureChannelRequest_EncodeableType, buffer))
                {
                    OpcUa_RequestHeader* reqHeader = NULL;
                    status =
                        SOPC_DecodeMsg_HeaderOrBody(buffer, &OpcUa_RequestHeader_EncodeableType, (void**) &reqHeader);
                    SOPC_UNUSED_RESULT(status);

                    // Just close the socket without any error (Part 6 §7.1.4)
                    SC_CloseSecureConnection(scConnection, eltId,
                                             true,  // consider immediate close since client should have closed now
                                             false, // still request to close socket just in case client did not
                                             OpcUa_BadSecureChannelClosed, "CLO request message received", reqHeader);
                }
                else
                {
                    // Close the socket after reporting an error (Part 6 §7.1.4)
                    // Note: use a security check failure error since it is an incorrect use of protocol
                    SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadSecurityChecksFailed,
                                             "Invalid CLO request message", NULL);
                }
            }
            else
            {
                // Close the socket after reporting an error (Part 6 §7.1.4)
                // Note: use a security check failure error since either SC is not established or unexpected type of
                // message was sent
                SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadSecurityChecksFailed,
                                         "Failure when encoding a message to send on the secure connection", NULL);
            }
        }
        // else: nothing to do (=> socket should already be required to close)
        SOPC_Buffer_Delete(buffer);
        break;
    }
    case INT_SC_RCV_MSG_CHUNKS:
    {
        /* eltId = secure channel connection index,
           params = (SOPC_Buffer*) buffer,
           auxParam = requestId (server) or requestHandle (client)*/
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_RCV_MSG_CHUNKS scIdx=%" PRIu32 " reqId/Handle=%" PRIuPTR, eltId,
                               auxParam);

        scConnection = SC_GetConnection(eltId);

        if (scConnection != NULL)
        {
            if (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
            {
                SOPC_ASSERT((void*) params != NULL);
                // Do not delete buffer since it is provided to services.
                // Server side: request received, its request Id is provided to be returned in the response.
                // Client side: response received, no request Id provided (no response to send).
                if (scConnection->isServerConnection)
                {
                    SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SERVICE_RCV_REQUEST,
                                           eltId,     // secure connection id
                                           params,    // buffer
                                           auxParam); // request Id
                }
                else
                {
                    SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SERVICE_RCV_MSG,
                                           eltId,  // secure connection id
                                           params, // buffer
                                           0);
                }
            }
            else
            {
                // Error case: close the socket with security check failure since SC is not established
                SC_CloseSecureConnection(
                    scConnection, eltId, false, false, OpcUa_BadSecurityChecksFailed,
                    "SecureConnection: received an OpcUa message on not established secure connection", NULL);

                // In other case, buffer has been transmitted to services layer
                SOPC_Buffer_Delete((SOPC_Buffer*) params);
            }
        }
        break;
    }
    case INT_SC_RCV_MSG_CHUNK_ABORT:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: INT_SC_RCV_MSG_CHUNK_ABORT scIdx=%" PRIu32,
                               eltId);

        /* eltId = secure channel connection index,
           params = (SOPC_Buffer*) buffer,
           auxParam = requestId */
        status = SOPC_STATUS_NOK;
        scConnection = SC_GetConnection(eltId);
        errorStatus = SOPC_GoodGenericStatus;
        buffer = (void*) params;

        if (NULL != scConnection && NULL != buffer)
        {
            // Note: Abort chunk message has same message content than ERR message
            //       (except it was contained in a secure message with security layer)
            status = SC_ClientTransition_ReceivedErrorMsg(buffer, &errorStatus, &errorReason);
        }

        if (SOPC_STATUS_OK == status)
        {
            SOPC_ASSERT(errorReason != NULL);

            // Part 6 (1.03) §6.7.3: "The receiver shall ignore the Message but shall not close the SecureChannel"
            if (scConnection->isServerConnection)
            {
                // Log a warning, client request is aborted
                SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                         "ScStateMgr: abort chunk message received with status=%" PRIX32
                                         " and reason=%s (scIdx=%" PRIu32 ")",
                                         errorStatus, errorReason, eltId);
            }
            else
            {
                // Part 6 (1.03) §6.7.3:
                // "The client shall report the error back to the Application as StatusCode for the request"
                SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SND_FAILURE,
                                       eltId,        // secure connection id
                                       auxParam,     // requestHandle
                                       errorStatus); // error status
            }
            SOPC_Free(errorReason);
        }
        else
        {
            // Uncertain errorStatus value printed here:
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr: Abort message received: error decoding status (%" PRIX32
                                   ") / reason (scIdx=%" PRIu32 ")",
                                   errorStatus, eltId);
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadDecodingError,
                                     "Invalid abort message received", NULL);
        }

        // Always delete buffer if not NULL
        SOPC_Buffer_Delete(buffer);
        break;
    case INT_SC_RCV_FAILURE:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_RCV_FAILURE scIdx=%" PRIu32 " statusCode=%" PRIXPTR, eltId,
                               auxParam);

        scConnection = SC_GetConnection(eltId);

        if (scConnection != NULL)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, (SOPC_StatusCode) auxParam,
                                     "Failure when receiving a message on the secure connection", NULL);
        } // else: nothing to do (=> socket should already be required to close)
        break;
    }
    case INT_SC_SND_FATAL_FAILURE:
    {
        // An error occurred and SC connection shall be closed
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_SND_FATAL_FAILURE scIdx=%" PRIu32 " reqId/Handle=%" PRIuPTR
                               " statusCode=%" PRIXPTR,
                               eltId, params, auxParam);

        SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SND_FAILURE,
                               eltId,     // secure connection id
                               params,    // request Id (server) / request Handle (client)
                               auxParam); // error status

        // else: without request Id, nothing can be treated for the failure
        scConnection = SC_GetConnection(eltId);

        if (scConnection != NULL)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, (SOPC_StatusCode) auxParam,
                                     "Failure when encoding a message to send on the secure connection", NULL);
        } // else: nothing to do (=> socket should already be required to close)
        break;
    }
    case INT_SC_SENT_ABORT_FAILURE:
    {
        // An abort final chunk has been sent and SC connection shall not be closed
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_SENT_ABORT_FAILURE scIdx=%" PRIu32 " reqId/Handle=%" PRIuPTR
                               " statusCode=%" PRIXPTR,
                               eltId, params, auxParam);

        SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SND_FAILURE,
                               eltId,     // secure connection id
                               params,    // request Id
                               auxParam); // error status
        break;
    }
    case INT_SC_RCV_ERR:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: INT_SC_RCV_ERR scIdx=%" PRIu32, eltId);

        /* id = secure channel connection index,
           auxParam = params = (SOPC_Buffer*) buffer */
        scConnection = SC_GetConnection(eltId);
        errorStatus = SOPC_GoodGenericStatus;
        errorReason = NULL;

        buffer = (void*) params;

        if (buffer != NULL)
        {
            status = SC_ClientTransition_ReceivedErrorMsg(buffer, &errorStatus, &errorReason);
        }

        if (SOPC_STATUS_OK == status)
        {
            SOPC_ASSERT(errorReason != NULL);
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr: ERR message received with status=%" PRIX32
                                   " and reason=%s (scIdx=%" PRIu32 ")",
                                   errorStatus, errorReason, eltId);
            SC_CloseSecureConnection(scConnection, eltId,
                                     true,  // consider immediate close since server should have closed now
                                     false, // still request to close socket just in case server did not
                                     errorStatus, errorReason, NULL);
            SOPC_Free(errorReason);
        }
        else
        {
            // Uncertain errorStatus value printed here:
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr: ERR message received: error decoding status (%" PRIX32
                                   ") / reason (scIdx=%" PRIu32 ")",
                                   errorStatus, eltId);
            SC_CloseSecureConnection(scConnection, eltId,
                                     true,  // consider immediate close since server should have closed now
                                     false, // still request to close socket just in case server did not
                                     OpcUa_BadSecureChannelClosed, "ERR message received", NULL);
        }

        // Always delete buffer if not NULL
        SOPC_Buffer_Delete(buffer);
        break;
    }
    case INT_EP_SC_CLOSE:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_EP_SC_CLOSE scIdx=%" PRIu32 " (reverse)EpCfgIdx=%" PRIuPTR, eltId,
                               auxParam);

        /* id = secure channel connection index */
        scConnection = SC_GetConnection(eltId);

        if (scConnection != NULL)
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadSecureChannelClosed,
                                     "Endpoint secure connection closed", NULL);
        }
        break;
    }
    case INT_SC_CLOSE:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: INT_SC_CLOSE scIdx=%" PRIu32 " reason=%s statusCode=%" PRIXPTR, eltId,
                               (void*) params == NULL ? "NULL" : (char*) params, auxParam);

        /* id = secure channel connection index */
        scConnection = SC_GetConnection(eltId);

        if (scConnection != NULL)
        {
            SC_CloseSecureConnection(scConnection, eltId,
                                     true, // it shall be closed immediately now
                                     false, (SOPC_StatusCode) auxParam, (char*) params, NULL);
        }
        break;
    }
    default:
        SOPC_ASSERT(false);
    }
}

void SOPC_SecureConnectionStateMgr_OnSocketEvent(SOPC_Sockets_OutputEvent event,
                                                 uint32_t eltId,
                                                 uintptr_t params,
                                                 uintptr_t auxParam)
{
    SOPC_UNUSED_ARG(params);
    SOPC_SecureConnection* scConnection = NULL;
    bool result = false;

    switch (event)
    {
    case SOCKET_CREATED:
        // CLIENT side (or SERVER side with ReverseHello)
        /* id = secure channel connection index,
           auxParam = socket index */

        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SOCKET_CREATED scIdx=%" PRIu32 " socketIdx=%" PRIuPTR, eltId, auxParam);
        SOPC_ASSERT(auxParam <= UINT32_MAX);

        scConnection = SC_GetConnection(eltId);

        // Connection shall be in INIT state in case of CLIENT and in REVERSE_INIT state in case of SERVER
        if (scConnection == NULL ||
            ((scConnection->state != SECURE_CONNECTION_STATE_TCP_INIT || scConnection->isServerConnection) &&
             (scConnection->state != SECURE_CONNECTION_STATE_TCP_REVERSE_INIT || !scConnection->isServerConnection)))
        {
            // In case of unidentified secure connection problem or wrong state,
            // close the socket
            SOPC_Sockets_EnqueueEvent(SOCKET_CLOSE, (uint32_t) auxParam, (uintptr_t) NULL, (uintptr_t) eltId);
            return;
        }

        // Associate socket to secure channel
        scConnection->socketIndex = (uint32_t) auxParam;
        if (scConnection->isServerConnection)
        {
            // Add connection into associated EP listener
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_CREATED, scConnection->serverEndpointConfigIdx,
                                                           (uintptr_t) NULL, (uintptr_t) eltId);
        }
        break;

    case SOCKET_CONNECTION:
        // CLIENT side (or SERVER side with ReverseHello)
        /* id = secure channel connection index,
           auxParam = socket index */

        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SOCKET_CONNECTION scIdx=%" PRIu32 " socketIdx=%" PRIuPTR, eltId, auxParam);
        SOPC_ASSERT(auxParam <= UINT32_MAX);

        scConnection = SC_GetConnection(eltId);

        // Connection shall be in INIT state in case of CLIENT and in REVERSE_INIT state in case of SERVER
        if (scConnection == NULL ||
            ((scConnection->state != SECURE_CONNECTION_STATE_TCP_INIT || scConnection->isServerConnection) &&
             (scConnection->state != SECURE_CONNECTION_STATE_TCP_REVERSE_INIT || !scConnection->isServerConnection)))
        {
            // In case of unidentified secure connection problem or wrong state,
            // close the socket
            SOPC_Sockets_EnqueueEvent(SOCKET_CLOSE, (uint32_t) auxParam, (uintptr_t) NULL, (uintptr_t) eltId);
            return;
        }

        if (scConnection->isServerConnection)
        {
            // Send a Reverse Hello message on TCP connection
            result = SC_ServerTransition_TcpReverseInit_To_TcpInit(scConnection, eltId);
        }
        else
        {
            // Send an Hello message on TCP connection
            result = SC_ClientTransition_TcpInit_To_TcpNegotiate(scConnection, eltId);
        }
        if (!result)
        {
            // Error case: close the secure connection if invalid state or unexpected error.
            //  (client case only on SOCKET_CONNECTION event)
            SC_CloseSecureConnection(scConnection, eltId, false, false, 0,
                                     "SecureConnection: closed on SOCKET_CONNECTION", NULL);
        }
        break;

    case SOCKET_FAILURE:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SOCKET_FAILURE scIdx=%" PRIu32 " socketIdx=%" PRIuPTR, eltId, auxParam);

        /* id = secure channel connection index,
           auxParam = socket index */
        scConnection = SC_GetConnection(eltId);
        if (scConnection != NULL)
        {
            // Since there was a socket failure, consider the socket close now
            SC_CloseSecureConnection(scConnection, eltId, true, true, 0,
                                     "SecureConnection: disconnected (SOCKET_FAILURE event)", NULL);
        }
        break;

    default:
        SOPC_ASSERT(false);
    }
}

void SOPC_SecureConnectionStateMgr_OnTimerEvent(SOPC_SecureChannels_TimerEvent event,
                                                uint32_t eltId,
                                                uintptr_t params,
                                                uintptr_t auxParam)
{
    SOPC_SecureConnection* scConnection = NULL;
    SOPC_SentRequestMsg_Context* msgCtx = NULL;
    bool outdatedTimer = false;

    switch (event)
    {
    /* Timer events */
    case TIMER_SC_CONNECTION_TIMEOUT:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: TIMER_SC_CONNECTION_TIMEOUT scIdx=%" PRIu32,
                               eltId);

        /* id = secure channel connection index*/
        scConnection = SC_GetConnection(eltId);

        if (scConnection == NULL)
        {
            return;
        }

        // Generation 0 means that no connection timer is active
        outdatedTimer = (0 == scConnection->connectionTimerGenerationCount ||
                         (uintptr_t) scConnection->connectionTimerGenerationCount != params);
        if (outdatedTimer)
        {
            // The timer of this event was cancelled or replaced after the event was posted,
            // so the event is ignored and the current timer is kept
            SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr: TIMER_SC_CONNECTION_TIMEOUT scIdx=%" PRIu32 " ignored (outdated timer)",
                                   eltId);
        }
        else
        {
            scConnection->connectionTimeoutTimerId = 0; // Timer is expired, do not keep reference on it

            // In case of client reverse connection, remove it from reverse endpoint immediately (next event)
            if (!scConnection->isServerConnection && scConnection->isReverseConnection &&
                SECURE_CONNECTION_STATE_TCP_REVERSE_INIT == scConnection->state)
            {
                SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_DISCONNECTED,
                                                               scConnection->clientReverseEpConfigIdx, (uintptr_t) NULL,
                                                               (uintptr_t) eltId);
            }

            // Do not close a secure channel established just after the timeout
            if (scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED &&
                scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
            {
                // SC_SC_CONNECTION_TIMEOUT will be generated in close SC function fpr client side
                SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTimeout,
                                         "SecureConnection: disconnected (TIMER_SC_CONNECTION_TIMEOUT event)", NULL);
            }
        }
        break;
    }
    case TIMER_SC_SERVER_REVERSE_HEL_WAIT:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: TIMER_SC_SERVER_REVERSE_HEL_WAIT scIdx=%" PRIu32, eltId);

        /* id = secure channel connection index*/
        scConnection = SC_GetConnection(eltId);

        if (scConnection == NULL)
        {
            return;
        }

        // Generation 0 means that no connection timer is active
        outdatedTimer = (0 == scConnection->connectionTimerGenerationCount ||
                         (uintptr_t) scConnection->connectionTimerGenerationCount != params);
        if (outdatedTimer)
        {
            // The timer of this event was cancelled or replaced after the event was posted,
            // so the event is ignored and the current timer is kept
            SOPC_Logger_TraceDebug(
                SOPC_LOG_MODULE_CLIENTSERVER,
                "ScStateMgr: TIMER_SC_SERVER_REVERSE_HEL_WAIT scIdx=%" PRIu32 " ignored (outdated timer)", eltId);
        }
        // Check Hello still not received (avoid closing a connection which received Hello just after timeout)
        else if (scConnection->isServerConnection && scConnection->isReverseConnection &&
                 SECURE_CONNECTION_STATE_TCP_INIT == scConnection->state)
        {
            scConnection->connectionTimeoutTimerId = 0; // Timer is expired, do not keep reference on it
            SOPC_Logger_TraceWarning(
                SOPC_LOG_MODULE_CLIENTSERVER,
                "ScStateMgr: reverse connection scIdx=%" PRIu32 " closed: no Hello received after ReverseHello", eltId);
            // ERR message is sent, then a new reverse connection is attempted (see SC_CloseSecureConnection)
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTimeout,
                                     "SecureConnection: no Hello received after ReverseHello", NULL);
        }
        break;
    }
    case TIMER_SC_SERVER_REVERSE_CONN_RETRY:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: TIMER_SC_SERVER_REVERSE_CONN_RETRY epCfgIdx=%" PRIu32
                               " reverseConnIdx=%" PRIuPTR,
                               eltId, params);

        SOPC_ASSERT(SOPC_IS_VALID_CLASSIC_EP_CONFIGURATION(eltId)); // Server EP (classic)
        SOPC_ASSERT(params < SOPC_MAX_REVERSE_CLIENT_CONNECTIONS);

        // Reset connection retry timer id
        secureListenersArray[eltId].reverseConnRetryTimerIds[params] = 0;

        // Generate SC_REVERSE_CONNECT events for connection state manager
        SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_EP_SC_REVERSE_CONNECT, eltId, (uintptr_t) NULL, params);
        break;
    }
    case TIMER_SC_CLIENT_OPN_RENEW:
    {
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: TIMER_SC_CLIENT_OPN_RENEW scIdx=%" PRIu32,
                               eltId);

        scConnection = SC_GetConnection(eltId);

        if (scConnection == NULL)
        {
            return;
        }

        scConnection->secuTokenRenewTimerId = 0; // Timer is expired, do not keep reference on it

        if (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED && !scConnection->isServerConnection &&
            !SC_ClientTransition_ScConnected_To_ScConnectedRenew(scConnection, eltId))
        {
            // Error case: close the connection
            SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadTcpInternalError,
                                     "Open secure channel forced renew failed", NULL);
        }
        break;
    }
    case TIMER_SC_REQUEST_TIMEOUT:
    {
        SOPC_ASSERT(auxParam <= UINT32_MAX);

        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: TIMER_SC_REQUEST_TIMEOUT scIdx=%" PRIu32 " reqId=%" PRIuPTR
                               " reqHandle=%" PRIuPTR,
                               eltId, auxParam, params);

        scConnection = SC_GetConnection(eltId);

        if (scConnection == NULL || scConnection->state == SECURE_CONNECTION_STATE_SC_CLOSED ||
            scConnection->state == SECURE_CONNECTION_STATE_SC_CLOSING)
        {
            return;
        }

        msgCtx = (SOPC_SentRequestMsg_Context*) SOPC_SLinkedList_FindFromId(
            scConnection->tcpSeqProperties.sentRequestIds, (uint32_t) auxParam);

        if (msgCtx == NULL)
        {
            return;
        }

        switch (msgCtx->msgType)
        {
        case SOPC_MSG_TYPE_SC_MSG:
            // Notifies the upper layer
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_REQUEST_TIMEOUT, eltId, (uintptr_t) NULL,
                                   msgCtx->requestHandle);
            break;
        case SOPC_MSG_TYPE_SC_OPN:
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr: OPN request timeout for response on scId=%" PRIu32, eltId);
            // The secure channel will then stay in RENEW if no response received
            break;
        default:
            // Other cases are also covered by the SC establishment timeout: no other action to do
            break;
        }

        // Set the response message as in expired to be ignored if received
        msgCtx->timeoutExpired = true;

        break;
    }
    default:
        SOPC_ASSERT(false);
    }
}

static void SOPC_Internal_Sc_RevalidatePeerCert(SOPC_SecureConnection* conn, uint32_t connIdx, bool isServer)
{
    SOPC_SecureChannel_Config* clientConfig = NULL;
    SOPC_Endpoint_Config* serverConfig = NULL;
    SOPC_PKIProvider* pkiProvider = NULL;

    if (isServer)
    {
        serverConfig = SOPC_ToolkitServer_GetEndpointConfig(conn->serverEndpointConfigIdx);
        if (NULL != serverConfig)
        {
            pkiProvider = serverConfig->serverConfigPtr->pki;
        }
    }
    else
    {
        clientConfig = SOPC_ToolkitClient_GetSecureChannelConfig(conn->secureChannelConfigIdx);
        if (NULL != clientConfig)
        {
            pkiProvider = clientConfig->clientConfigPtr->clientPKI;
        }
    }

    if (NULL != pkiProvider)
    {
        SOPC_Audit_Certificate_Error_Context context = {0};
        SOPC_PKI_Cert_Failure_Context failCtx = {0};
        context.opcua_error_code = OpcUa_BadUnexpectedError;
        SOPC_PKI_Type PKIType = isServer ? SOPC_PKI_TYPE_SERVER_APP : SOPC_PKI_TYPE_CLIENT_APP;
        const SOPC_CertificateList* cert = SC_PeerCertificate(conn);

        SOPC_Audit_Create_CertificateFailure_Context_Initialize(&context, cert);
        SOPC_ReturnStatus status = SOPC_CryptoProvider_Certificate_Validate(conn->cryptoProvider, pkiProvider, PKIType,
                                                                            cert, &context.opcua_error_code, &failCtx);
        // Note : transfer of allocated items in failCtx to context
        context.invalidHostname = failCtx.invalidHostname;
        context.invalidURI = failCtx.invalidURI;

        if (SOPC_STATUS_OK != status)
        {
            char* pThumbprint = SOPC_KeyManager_Certificate_GetCstring_SHA1(cert);
            const char* thumbprint = NULL == pThumbprint ? "NULL" : pThumbprint;
            SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                     "Closing secure channel idx=%" PRIu32
                                     ": certificate %s is not valid anymore after PKI trust list update",
                                     connIdx, thumbprint);
            SOPC_Free(pThumbprint);
            SC_CloseSecureConnection(conn, connIdx, false, false, OpcUa_BadSecurityChecksFailed,
                                     "Certificate is not valid anymore after PKI trust list update", NULL);
        }
        if (0 != context.opcua_error_code)
        {
            // Event must be raised before references are cleared
            SOPC_Audit_TriggerEvent_CertificateFailure(&context, conn->altClientAuditInfo,
                                                       SOPC_Time_GetCurrentTimeUTC(), NULL);
        }

        SOPC_Audit_Create_CertificateFailure_Context_Clear(&context);
    }
    else
    {
        SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER, "Sc_RevalidatePeerCert: unexpected NULL PKI provider");
    }
}

static void SOPC_Internal_Sc_CheckOwnCertChange(SOPC_SecureConnection* conn, uint32_t connIdx, bool isServer)
{
    SOPC_SecureChannel_Config* clientConfig = NULL;
    SOPC_Endpoint_Config* serverConfig = NULL;
    SOPC_KeyCertPair* ownKeyCertPair = NULL;

    if (isServer)
    {
        serverConfig = SOPC_ToolkitServer_GetEndpointConfig(conn->serverEndpointConfigIdx);
        if (NULL != serverConfig)
        {
            ownKeyCertPair = serverConfig->serverConfigPtr->serverKeyCertPair;
        }
    }
    else
    {
        clientConfig = SOPC_ToolkitClient_GetSecureChannelConfig(conn->secureChannelConfigIdx);
        if (NULL != clientConfig)
        {
            ownKeyCertPair = clientConfig->clientConfigPtr->clientKeyCertPair;
        }
    }
    if (NULL != ownKeyCertPair)
    {
        const SOPC_CertificateList* cert = SC_OwnCertificate(conn);

        SOPC_SerializedCertificate* ownCert = NULL;
        uint8_t* scCertData = NULL;
        uint32_t scCertLen = 0;
        SOPC_ReturnStatus status = SOPC_KeyManager_Certificate_ToDER(cert, &scCertData, &scCertLen);

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_KeyCertPair_GetSerializedCertCopy(ownKeyCertPair, &ownCert);
        }

        // Check if SC certificate is the current application certificate
        if (SOPC_STATUS_OK == status)
        {
            if (scCertLen != ownCert->length)
            {
                status = SOPC_STATUS_WOULD_BLOCK;
            }
            else
            {
                int comparison = memcmp(scCertData, ownCert->data, (size_t) scCertLen);
                status = (comparison == 0) ? SOPC_STATUS_OK : SOPC_STATUS_WOULD_BLOCK;
            }
        }

        if (SOPC_STATUS_OK != status)
        {
            char* pThumbprint = SOPC_KeyManager_Certificate_GetCstring_SHA1(cert);
            const char* thumbprint = NULL == pThumbprint ? "NULL" : pThumbprint;
            SOPC_Logger_TraceWarning(
                SOPC_LOG_MODULE_CLIENTSERVER,
                "Closing secure channel idx=%" PRIu32
                ": certificate %s is not valid anymore after application (key /) certificate update",
                connIdx, thumbprint);
            SOPC_Free(pThumbprint);
            SC_CloseSecureConnection(conn, connIdx, false, false, OpcUa_BadSecurityChecksFailed,
                                     "Certificate is not valid anymore after application (key /) certificate update",
                                     NULL);
        }

        SOPC_Free(scCertData);
        SOPC_KeyManager_SerializedCertificate_Delete(ownCert);
    } // else : no key/cert
}

static void SOPC_Internal_SC_ReEvaluate(SOPC_SecureConnection* conn,
                                        uint32_t connIdx,
                                        uintptr_t isServer,
                                        uintptr_t isOwnCert)
{
    const bool bIsServer = (bool) isServer;
    const bool bIsOwnCert = (bool) isOwnCert;

    if (bIsServer != conn->isServerConnection)
    {
        return;
    }
    if (SECURE_CONNECTION_STATE_SC_CONNECTED != conn->state &&
        SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW != conn->state)
    {
        return;
    }

    if (bIsOwnCert)
    {
        SOPC_Internal_Sc_CheckOwnCertChange(conn, connIdx, bIsServer);
    }
    else
    {
        SOPC_Internal_Sc_RevalidatePeerCert(conn, connIdx, bIsServer);
    }
}

static const char* SC_DISCONNECT_status_code_to_reason(SOPC_StatusCode errorStatus)
{
    switch (errorStatus)
    {
    case OpcUa_BadSecureChannelClosed:
        return "Closing secure channel on application request";
    case OpcUa_BadSessionNotActivated:
        return "Closing secure channel due to maximum reached (last attempt or oldest without session)";
    case OpcUa_BadTypeMismatch:
        return "Closing secure channel on reception of unexpected OPC UA message type";
    case OpcUa_BadDecodingError:
        return "Closing secure channel on reception of unknown or invalid OPC UA message type";
    default:
        SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_CLIENTSERVER,
                                 "Unexpected status code reason for SC_DISCONNECT params: %" PRIX32, errorStatus);
        return "Unexpected SecureChannel disconnection event reason";
    }
}

void SOPC_SecureConnectionStateMgr_Dispatcher(SOPC_SecureChannels_InputEvent event,
                                              uint32_t eltId,
                                              uintptr_t params,
                                              uintptr_t auxParam)
{
    bool result = false;
    const char* errorMsg = "";
    uint32_t idx = 0;
    uint32_t scCfgIdx = 0;
    SOPC_SecureChannel_Config* scConfig = NULL;
    SOPC_SecureConnection* scConnection = NULL;
    uint32_t reverseEpCfgIdx = 0;
    SOPC_StatusCode errorStatus = SOPC_GoodGenericStatus; // Good
    const char* eventString = NULL;
    switch (event)
    {
    /* Services events: */
    /* Services manager -> SC connection state manager */
    case SC_CONNECT:
    case SC_REVERSE_CONNECT:
        if (SC_CONNECT == event)
        {
            eventString = "SC_CONNECT";
            // id = secure channel configuration index
            SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: SC_CONNECT scCfgIdx=%" PRIu32, eltId);
            scCfgIdx = eltId;
        }
        else if (SC_REVERSE_CONNECT == event)
        {
            eventString = "SC_REVERSE_CONNECT";
            // id = reverse endpoint configuration index
            // params = (uint32_t) secure channel configuration index
            SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ScStateMgr: SC_REVERSE_CONNECT reverseEpCfg=%" PRIu32 " scCfgIdx=%" PRIuPTR, eltId,
                                   params);
            scCfgIdx = (uint32_t) params;
            reverseEpCfgIdx = eltId;
        }

        /* id = secure channel connection configuration index */

        /* Define INIT state of a client */
        scConfig = SOPC_ToolkitClient_GetSecureChannelConfig(scCfgIdx);
        if (scConfig != NULL)
        {
            result = SC_InitNewConnection(&idx, NULL);
            if (result)
            {
                SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "ScStateMgr: %s scCfgIdx=%" PRIu32 " => new scIdx=%" PRIu32, eventString,
                                       scCfgIdx, idx);

                scConnection = SC_GetConnection(idx);
                SOPC_ASSERT(scConnection != NULL);
                // record the secure channel connection configuration
                scConnection->secureChannelConfigIdx = scCfgIdx;

                result = sc_init_key_and_certs(scConnection);
                errorMsg = "Failed to initialize keys and certificates for connection";
            }
            else
            {
                // Error case: notify services that it failed
                // TODO: add a connection failure ? (with config idx + (optional) connection id)
                SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "ScStateMgr: %s scCfgIdx=%" PRIu32 " failed to create new connection",
                                       eventString, scCfgIdx);
                SOPC_EventHandler_Post(secureChannelsEventHandler, SC_CONNECTION_TIMEOUT, scCfgIdx, (uintptr_t) NULL,
                                       0);
                return;
            }
        }

        if (result)
        {
            // Require a socket connection for this secure connection

            // Activate SC connection timeout (client side)
            SOPC_ReturnStatus status = SC_StartConnectionEstablishTimer(scConnection, idx);
            if (SOPC_STATUS_OK == status)
            {
                if (SC_CONNECT == event)
                {
                    // URL is not modified but API cannot allow to keep const qualifier: cast to const on treatment
                    SOPC_GCC_DIAGNOSTIC_IGNORE_CAST_CONST
                    SOPC_Sockets_EnqueueEvent(SOCKET_CREATE_CONNECTION, idx, (uintptr_t) SOPC_strdup(scConfig->url), 0);
                    SOPC_GCC_DIAGNOSTIC_RESTORE
                }
                else if (SC_REVERSE_CONNECT == event)
                {
                    scConnection->isReverseConnection = true;
                    scConnection->clientReverseEpConfigIdx = reverseEpCfgIdx;
                    scConnection->state = SECURE_CONNECTION_STATE_TCP_REVERSE_INIT;
                    SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_REVERSE_EP_REQ_CONNECTION, reverseEpCfgIdx,
                                                                   (uintptr_t) NULL, (uintptr_t) idx);
                }
            }
            else
            {
                result = false;
                errorMsg = "Failed to create a timer for connection establishment timeout";
                SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                       "ScStateMgr: %s scCfgIdx=%" PRIu32 " failed to activate SC time out",
                                       eventString, scCfgIdx);
            }
        }
        if (!result)
        {
            SC_CloseSecureConnection(scConnection, idx, true, true, OpcUa_BadResourceUnavailable, errorMsg, NULL);
        }
        break;
    case SC_DISCONNECT:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER, "ScStateMgr: SC_DISCONNECT scIdx=%" PRIu32, eltId);

        /* id = secure channel connection index
         * params = status code reason */
        scConnection = SC_GetConnection(eltId);
        errorStatus = (SOPC_StatusCode) params;
        if (scConnection != NULL)
        {
            if (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW)
            {
                if (scConnection->isServerConnection)
                {
                    // Server side
                    SC_CloseSecureConnection(scConnection, eltId, false, false, OpcUa_BadSecureChannelClosed,
                                             SC_DISCONNECT_status_code_to_reason(errorStatus), NULL);
                }
                else
                {
                    // Client side
                    SC_ClientTransition_Connected_To_Disconnected(scConnection, eltId);
                }
                result = true;
            }
            if (!result)
            {
                SC_CloseSecureConnection(
                    scConnection, eltId, false, false, OpcUa_BadTcpInternalError,
                    "Invalid secure connection state or error when sending a close secure channel request", NULL);
            }
        }
        // else => nothing to do, services should be notified that SC was already closed before calling disconnect
        // if SC connection was valid
        break;

    case SC_SERVICE_SND_MSG:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SC_SERVICE_SND_MSG scIdx=%" PRIu32 " reqId/Handle=%" PRIuPTR, eltId,
                               auxParam);

        /* id = secure channel connection index,
           params = (SOPC_Buffer*) received buffer,
           auxParam = request Id context if response (server) / request Handle context if request (client) */
        scConnection = SC_GetConnection(eltId);
        if (NULL == scConnection || (scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED &&
                                     scConnection->state != SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW))
        {
            if (NULL == scConnection)
            {
                errorStatus = OpcUa_BadSecureChannelIdInvalid;
            }
            else
            {
                errorStatus = OpcUa_BadSecureChannelClosed;
            }
            SOPC_EventHandler_Post(secureChannelsEventHandler, SC_SND_FAILURE,
                                   eltId,        // secure connection id
                                   auxParam,     // request Id (server) / request Handle (client)
                                   errorStatus); // error status

            // buffer: deleted if not NULL
            SOPC_Buffer_Delete((SOPC_Buffer*) params);
        }
        else
        {
            // buffer: transferred to be sent
            SOPC_SecureChannels_EnqueueInternalEventAsNext(INT_SC_SND_MSG_CHUNKS, eltId, params, auxParam);
        }
        break;
    case SC_SERVICE_SND_ERR:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SC_SERVICE_SND_ERR scIdx=%" PRIu32 " sc=%" PRIX32 " reqId/Handle=%" PRIuPTR,
                               eltId, (SOPC_StatusCode) params, auxParam);

        /* id = secure channel connection index,
           params = (SOPC_StatusCode) encoding failure status code (response too large, etc)
           auxParam = (uint32_t) request Id context of response (server) */
        scConnection = SC_GetConnection(eltId);
        if (NULL != scConnection && (scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED ||
                                     scConnection->state == SECURE_CONNECTION_STATE_SC_CONNECTED_RENEW))
        {
            SC_CloseSecureConnection(scConnection, eltId, false, false, (SOPC_StatusCode) params,
                                     "Error requested by services layer", NULL);
        } // else: this event is only used by server and send failure on abort message should be ignored
        break;
    case SC_DISCONNECTED_ACK:
        scCfgIdx = (uint32_t) params;
        scConnection = SC_GetConnection(eltId);
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SC_DISCONNECTED_ACK scIdx=%" PRIu32 " scCfgIdx=%" PRIu32, eltId, scCfgIdx);
        if (0 != scCfgIdx)
        {
            result = SOPC_ToolkitServer_RemoveSecureChannelConfig(scCfgIdx);
            if (!result)
            {
                SOPC_Logger_TraceError(
                    SOPC_LOG_MODULE_CLIENTSERVER,
                    "ServicesMgr: SC_DISCONNECTED_ACK: remove scCfgIdx=%" PRIu32 " failed (not found)", scCfgIdx);
            }
        }
        if (NULL != scConnection && SECURE_CONNECTION_STATE_SC_CLOSING == scConnection->state)
        {
            // Finalize to free the SC connection for further use
            scConnection->state = SECURE_CONNECTION_STATE_SC_CLOSED;
        }
        else
        {
            SOPC_Logger_TraceError(SOPC_LOG_MODULE_CLIENTSERVER,
                                   "ServicesMgr: SC_DISCONNECTED_ACK: invalid connection or state for scIdx=%" PRIu32,
                                   eltId);
        }
        break;
    case SCS_REEVALUATE_SCS:
        SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_CLIENTSERVER,
                               "ScStateMgr: SCS_REEVALUATE_SCS isServer=%" PRIuPTR " isOwnCert=%" PRIuPTR, params,
                               auxParam);
        SC_ApplyToAllSCs(&SOPC_Internal_SC_ReEvaluate, params, auxParam);
        break;
    default:
        // Already filtered by secure channels API module
        SOPC_ASSERT(false);
    }
}
