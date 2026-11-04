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

#include <inttypes.h>
#include <stdbool.h>

#include "sopc_sub_scheduler.h"

#include "sopc_array.h"
#include "sopc_assert.h"
#include "sopc_atomic.h"
#include "sopc_crypto_provider.h"
#include "sopc_eth_sockets.h"
#include "sopc_event_timer_manager.h"
#include "sopc_helper_endianness_cfg.h"
#include "sopc_helper_string.h"
#include "sopc_logger.h"
#include "sopc_macros.h"
#include "sopc_mem_alloc.h"
#include "sopc_missing_c99.h"
#include "sopc_mqtt_transport_layer.h"
#include "sopc_mutexes.h"
#include "sopc_pubsub_constants.h"
#include "sopc_pubsub_helpers.h"
#include "sopc_pubsub_protocol.h"
#include "sopc_reader_layer.h"
#include "sopc_sub_sockets_mgr.h"
#include "sopc_threads.h"
#include "sopc_udp_sockets.h"

typedef const char* ro_string_t;

/********************************************************************************************************
 * SUBSCRIBER SECURITY CONTEXT
 * This module uses a specific context for security management.
 * A callback is given to the Network Message function to retrieve
 *   Security mode, sequence number and Group keys from information received in a message
 *
 * Entry Points are
 *  - SOPC_SubScheduler_Add_Security_Ctx
 *  - SOPC_SubScheduler_Get_Security_Infos
 ********************************************************************************************************/

/**
 * Add data related to a Reader Group in Susbcriber security context
 */
static void SOPC_SubScheduler_Add_Security_Ctx(const SOPC_ReaderGroup* group);

/**
 * Search in Subscriber security context the data associated to a token id, publisher id and writer group id
 * If no context is found, it means the subscriber is not configured to manage security from this parameter.
 * This function is given as callback to the Network Message decoder.
 *
 * \param tokenId tokenId of a received message
 * \param pubCtx a context related to a Publisher found in the Subscriber security context
 * \param writerGroupId writer group id of a received message
 * \param security[out] a pointer to security data or NULL in wrong case.
 * \return SOPC_PubSub_SecurityStatus
 */
static SOPC_PubSub_SecurityStatus SOPC_SubScheduler_Get_Security_Infos(uint32_t tokenId,
                                                                       const SOPC_Conf_PublisherId pubId,
                                                                       uint16_t writerGroupId,
                                                                       SOPC_PubSub_SecurityType** security);

/**
 * Structure to link a key (publisher, writer group) to a security configuration:
 */
typedef struct SOPC_SubScheduler_Security_Reader_Ctx
{
    /* Writer Group associated to the Reader.
       Writer Group is used as key to retrieve the security infos since it defines the Security Group
       Reader Groups and their filtered Writer Group ( through DataSetReader ) should have same Security Mode
    */
    uint16_t writerGroupId;
    SOPC_PubSub_SecurityType security;
} SOPC_SubScheduler_Security_Reader_Ctx;

/**
 * Context related to publisher of configured messages.
 * These structure links a publisher id to a sequence number and a list of the security configuration.
 *  - pubId : Publisher id to identify this Publisher context
 *  - currentTokenId : last processed Token Id. When Publisher switch to next token Id, message with previous Token Id
 * are rejected.
 *  - currentSequenceNumber : last processed sequence number of this publisher
 *  - readers : array of SOPC_SubScheduler_Security_Reader_Ctx containing writer group and security information
 */
typedef struct SOPC_SubScheduler_Security_Pub_Ctx
{
    SOPC_Conf_PublisherId pubId;
    uint32_t currentTokenId;
    uint32_t currentSequenceNumber; // TODO : for future version, it should be an array, one per token id
    SOPC_Array* readers;            // SOPC_SubScheduler_Security_Reader_Ctx
} SOPC_SubScheduler_Security_Pub_Ctx;

/**
 * Create of Publisher Context or NULL if out of memory.
 * Returned object should be cleared with SOPC_SubScheduler_Pub_Ctx_Clear then freed with SOPC_Free
 */
static SOPC_SubScheduler_Security_Pub_Ctx* SOPC_SubScheduler_Pub_Ctx_Create(const SOPC_Conf_PublisherId* pubId);

/**
 * Free of Publisher Context
 */
static void SOPC_SubScheduler_Pub_Ctx_Clear(SOPC_SubScheduler_Security_Pub_Ctx* ctx);

/**
 * Search in Subscriber security context the data associated a publisher.
 * If no context is found, it means the subscriber is not configured to manage security from this publisher
 *
 * \param pubId publisher id of a received message
 * \return a context related to a publisher or NULL if not found
 */
static SOPC_SubScheduler_Security_Pub_Ctx* SOPC_SubScheduler_Get_Security_Pub_Ctx(const SOPC_Conf_PublisherId pubId);

/**
 * Create of Reader Context or NULL if out of memory.
 */
static SOPC_SubScheduler_Security_Reader_Ctx* SOPC_SubScheduler_Reader_Ctx_Create(const SOPC_Conf_PublisherId* pubId,
                                                                                  uint16_t writerGroupId,
                                                                                  const char* securityGroupId,
                                                                                  SOPC_SecurityMode_Type mode);

/**
 * Search in Subscriber security context the data associated to a writer group id
 * If no context is found, it means the subscriber is not configured to manage security from this publisher
 *
 * \param pubCtx a context related to a Publisher found in the Subscriber security context
 * \param writerGroupId writer group id of a received message
 * \return a context related to a DataSet Reader or NULL if not found
 */
static SOPC_SubScheduler_Security_Reader_Ctx* SOPC_SubScheduler_Pub_Ctx_Get_Reader_Ctx(
    SOPC_SubScheduler_Security_Pub_Ctx* pubCtx,
    uint16_t writerGroupId);

// END SUBSCRIBER SECURITY CONTEXT

/**
 * @brief Initialize data related to a DataSetWriter (relative to a publisher).
 * If already initialized, ignore the initialization.
 *
 * @param pubId PublisherId attach to a networkMessage
 * @param timeoutIntervalMs Message Receive timeout between two dataSetMessage
 * @param reader DataSetReader attached to a dataSetMessage
 */
static void SOPC_SubScheduler_Init_Writer_Ctx(const SOPC_Conf_PublisherId* pubId,
                                              double timeoutIntervalMs,
                                              const SOPC_DataSetReader* reader);

/**
 * @brief Function called to update DataSetMessage timeout when decoded
 *
 * @param pubId PublisherId attach to a networkMessage
 * @param groupId WriterGroupId attach to a dataSetMessage
 * @param writerId DataSetWriterId attach to a dataSetMessage
 */
static void SOPC_UpdateDSMTimeout(const SOPC_Conf_PublisherId* pubId, const uint16_t groupId, const uint16_t writerId);

/**
 * @brief Check if sequence number is newer for the given tuple (PublisherId, DataSetWriterId) and
 * received sequence number.
 *
 * @param pubId PublisherId attach to a networkMessage
 * @param groupId WriterGroupId attach to a dataSetMessage
 * @param writerId DataSetW attach to a dataSetMessage
 * @param receivedSN received sequence number
 * @return true if sequence number received is newer and valid
 * @return false if sequence number received is older or invalid
 */
static bool SOPC_SubScheduler_Is_Writer_SN_Newer(const SOPC_Conf_PublisherId* pubId,
                                                 const uint16_t groupId,
                                                 const uint16_t writerId,
                                                 const uint16_t receivedSN);

/**
 * @brief Retrieve the ::SOPC_TargetVariableCtx associated to a tuple (PublisherId, WriterGroupId, DataSetWriterId)
 *
 * @param pubId PublisherId of the received message
 * @param groupId WriterGroupId of the received message
 * @param writerId  DataSetWriterId of the received message
 * @return a well initialized ::SOPC_TargetVariableCtx object if the tuple (PublisherId, WriterGroupId, DataSetWriterId)
 * is found. NULL otherwise
 */
static SOPC_TargetVariableCtx* SOPC_GetTargetVariableCtx(const SOPC_Conf_PublisherId* pubId,
                                                         const uint16_t groupId,
                                                         const uint16_t writerId);

typedef struct SOPC_SubScheduler_Writer_Ctx
{
    SOPC_Conf_PublisherId pubId;
    uint16_t writerId;
    uint16_t groupId;
    bool dataSetMessageSequenceNumberSet;
    int32_t
        dataSetMessageSequenceNumber; //  Sequence number are encode on a uint16 but to use atomic we use int32 types
    SOPC_HighRes_TimeReference* timeout;
    double timeoutIntervalMs;
    SOPC_PubSubState connectionMode;
    SOPC_TargetVariableCtx* targetVariable;
} SOPC_SubScheduler_Writer_Ctx;

// End of data set writer context

static bool SOPC_SubScheduler_Start_Sockets(int threadPriority);

/* Transport context. One per connection */
typedef struct SOPC_SubScheduler_TransportCtx SOPC_SubScheduler_TransportCtx;

// Function to clear a transport context. To be implemented for each protocol
typedef void (*SOPC_SubScheduler_TransportCtx_Clear)(SOPC_SubScheduler_TransportCtx*);

static void SOPC_SubScheduler_CtxUdp_Clear(SOPC_SubScheduler_TransportCtx*);

/* Callback defined to release mqtt transport sync context */
static void SOPC_SubScheduler_CtxMqtt_Clear(SOPC_SubScheduler_TransportCtx*);

/* Callback defined to release ethernet transport context */
static void SOPC_SubScheduler_CtxEth_Clear(SOPC_SubScheduler_TransportCtx*);

/* Return writer context identified by tuple [pubId, groupId, writerId], NULL if no writerContext has been found */
static SOPC_SubScheduler_Writer_Ctx* findWriterContext(const SOPC_Conf_PublisherId* pubId,
                                                       const uint16_t groupId,
                                                       const uint16_t writerId);
struct SOPC_SubScheduler_TransportCtx
{
    SOPC_PubSubProtocol_Type protocol;
    SOPC_PubSubConnection* connection;
    SOPC_SubScheduler_TransportCtx_Clear fctClear;

    // specific to SOPC_PubSubProtocol_UDP
    SOPC_Socket sock;

    // specific to SOPC_PubSubProtocol_MQTT
    MqttContextClient* mqttClient;
    const char** mqttTopics;

    // specific to SOPC_PubSubProtocol_ETH
    SOPC_ETH_Socket_ReceiveAddressInfo* ethAddr;
};

static struct
{
    /* Managing start / stop phase */
    /* TODO: enum states, factorize with pub */
    int32_t isStarted;
    int32_t processingStartStop;

    /* Input parameters */
    SOPC_PubSubConfiguration* config;
    SOPC_SubTargetVariableConfig* targetConfig;
    SOPC_SubscriberStateChanged_Func* pStateCallback;

    /* Internal context. This is the main publisher state. The Error state can only be reached
     * if the configuration is incorrect (network reading is failing).
     * Each DSM can have its own specific status. See DSM individual state in writerCtx. */
    SOPC_PubSubState state;

    SOPC_Buffer* receptionBufferSockets; /*For all socket connections (UDP / raw Ethernet)*/
    SOPC_Buffer* receptionBufferMQTT;    /*For all MQTT connections*/

    uint32_t nbConnections;
    SOPC_SubScheduler_TransportCtx* transport;

    // specific to SOPC_PubSubProtocol_UDP
    uint16_t nbSockets;
    SOPC_Socket* sockArray;

    /* UADP Security */
    // Array of SOPC_SubScheduler_Security_Pub_Ctx
    // One element by publisher id : actually same key and same group for all module
    // TODO future version, it should contain one element per (publisherid, tokenid)
    SOPC_Array* securityCtx;

    /* DataSetWriters context (current sequence number, timeout).
     * DataSetWriter is uniquely identified by PublisherId + DataSetWriterId (see §6.2.4.1)
     * It is an array of SOPC_PUBSUB_MAX_PUBLISHER_PER_SCHEDULER element of type SOPC_SubScheduler_Writer_Ctx */
    SOPC_Array* writerCtx;

    /* Callback to notify gaps in received DataSetMessage sequence number
     * (only when received is newer regarding part 14 definition)*/
    SOPC_SubscriberDataSetMessageSNGap_Func* dsmSnGapCallback;

    /* Minimum timeout over all Subscriber DSM. This is used as a sleep parameter which has millisecond resolution */
    uint32_t minTimeoutSubMs;

    /* Clock used to update and check DSM Timeout
     * Shared by the MQTT reception callback and the socket-manager timeout thread. */
    SOPC_HighRes_TimeReference* timeoutClockReference;
    bool mqttThreadEnabled;
    SOPC_Mutex timeoutMutex;

} schedulerCtx = {.isStarted = false,
                  .processingStartStop = false,

                  .config = NULL,
                  .targetConfig = NULL,
                  .pStateCallback = NULL,

                  .state = SOPC_PubSubState_Disabled,

                  .receptionBufferSockets = NULL,
                  .receptionBufferMQTT = NULL,

                  .nbConnections = 0,
                  .transport = NULL,

                  .nbSockets = 0,
                  .sockArray = NULL,

                  .securityCtx = NULL,
                  .writerCtx = NULL,
                  .dsmSnGapCallback = NULL,
                  .minTimeoutSubMs = 0,
                  .timeoutClockReference = NULL,
                  .mqttThreadEnabled = false,
                  .timeoutMutex = SOPC_INVALID_MUTEX};

/* Run application callbacks outside the timeout mutex: a callback may call back into the scheduler. */
static void SOPC_SubScheduler_NotifyDsmStateChanged(SOPC_SubScheduler_Writer_Ctx* ctx, SOPC_PubSubState new)
{
    if (NULL != schedulerCtx.pStateCallback)
    {
        schedulerCtx.pStateCallback(&ctx->pubId, ctx->groupId, ctx->writerId, new);
    }
    if (SOPC_PubSubState_Error == new || SOPC_PubSubState_Disabled == new)
    {
        if (schedulerCtx.mqttThreadEnabled)
        {
            SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Lock(&schedulerCtx.timeoutMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
        }

        ctx->dataSetMessageSequenceNumberSet = false;
        SOPC_Atomic_Int_Set(&ctx->dataSetMessageSequenceNumber, 0);

        // Only invalidate the security SN; do not retrieve or change the keys.
        SOPC_SubScheduler_Security_Pub_Ctx* pubCtx = SOPC_SubScheduler_Get_Security_Pub_Ctx(ctx->pubId);
        if (NULL != pubCtx)
        {
            SOPC_SubScheduler_Security_Reader_Ctx* readerCtx =
                SOPC_SubScheduler_Pub_Ctx_Get_Reader_Ctx(pubCtx, ctx->groupId);
            if (NULL != readerCtx)
            {
                readerCtx->security.sequenceNumberSet = false;
            }
        }

        if (schedulerCtx.mqttThreadEnabled)
        {
            SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Unlock(&schedulerCtx.timeoutMutex);
            SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
        }
    }
}

/* Protect the comparison and update of the DSM mode with the same mutex used by timeout checks. */
static void SOPC_SubScheduler_UpdateDsmState(SOPC_SubScheduler_Writer_Ctx* ctx, SOPC_PubSubState new)
{
    SOPC_ASSERT(NULL != ctx);
    const bool changed = (new != ctx->connectionMode);
    if (changed)
    {
        ctx->connectionMode = new;
    }

    if (changed)
    {
        SOPC_SubScheduler_NotifyDsmStateChanged(ctx, new);
    }
}

// Set the new global mode.
static void set_new_state(SOPC_PubSubState new)
{
    if ((SOPC_PubSubState) SOPC_Atomic_Int_Get((int32_t*) &schedulerCtx.state) == new)
    {
        return;
    }

    // Update "Global" state of Subscriber.
    if (NULL != schedulerCtx.pStateCallback)
    {
        schedulerCtx.pStateCallback(NULL, 0, 0, new);
    }
    SOPC_Atomic_Int_Set((int32_t*) &schedulerCtx.state, (int32_t) new);

    // On startup, all DSM states are already Disabled. Do not reset them after
    // publishing the Operational state: reception may have started in the meantime.
    // For other states, update DSM states accordingly.
    if (SOPC_PubSubState_Operational != new)
    {
        const size_t nbCtx = SOPC_Array_Size(schedulerCtx.writerCtx);
        for (size_t i = 0; i < nbCtx; i++)
        {
            SOPC_SubScheduler_Writer_Ctx* ctx = SOPC_Array_Get_Ptr(schedulerCtx.writerCtx, i);
            SOPC_ASSERT(NULL != ctx);
            SOPC_SubScheduler_UpdateDsmState(ctx, new);
        }
    }
}

/**
 * \brief Create an array of pointer storing mqttTopic.
 *        Get all topics from each ReaderGroup (one topic by ReaderGroup) and store it in this array.
 *        If the mqttTopic isn't defined in a ReaderGroup, it is filled with the defaultTopic
 *        (see SOPC_Allocate_MQTT_DefaultTopic()) and stored in the array.
 *
 * \param connection        PubSubConnection information
 *
 * \return Array of pointer storing mqttTopic
 *         The return value shall be freed by caller after use
 */
static ro_string_t* create_mqtt_topics_from_ReaderGroups(const SOPC_PubSubConnection* connection)
{
    const uint16_t nbReaderGroups = SOPC_PubSubConnection_Nb_ReaderGroup(connection);
    ro_string_t* topic = SOPC_Calloc(nbReaderGroups, sizeof(*topic));
    for (uint16_t rg_i = 0; rg_i < nbReaderGroups; rg_i++)
    {
        SOPC_ReaderGroup* group = SOPC_PubSubConnection_Get_ReaderGroup_At(connection, rg_i);
        const SOPC_Conf_PublisherId* pubId = SOPC_ReaderGroup_Get_PublisherId(group);
        const char* topic_buf = SOPC_ReaderGroup_Get_MqttTopic(group);
        if (NULL != topic_buf)
        {
            topic[rg_i] = topic_buf;
        }
        else
        {
            char* defaultTopic = SOPC_Allocate_MQTT_DefaultTopic(pubId, SOPC_ReaderGroup_Get_GroupId(group));
            SOPC_ReaderGroup_Set_MqttTopic(group, defaultTopic);
            // It is necessary to give the new pointer used in the WriterGroup, which will be released with the
            // WriterGroup.
            topic[rg_i] = SOPC_ReaderGroup_Get_MqttTopic(group);
            SOPC_Free(defaultTopic);
        }
    }
    return topic;
}

/* The generic callback that decode message and call the configuration-defined callback SetVariables */
static SOPC_ReturnStatus on_message_received(SOPC_PubSubConnection* pDecoderContext,
                                             SOPC_PubSubState state,
                                             SOPC_Buffer* buffer,
                                             SOPC_SubTargetVariableConfig* config);

/* The callback for received messages specific to sockets (UDP or raw Ethernet) transport */
static void on_socket_message_received(void* pInputIdentifier, SOPC_Socket sock);

/** \brief The callback for received messages specific to the MQTT transport
 *
 * \param pCtx  Transport context handle
 * \param data  Pointer to received data
 * \param size  Size of data received, in bytes
 * \param pInputIdentifier  User context identifying the connection
 */
static void on_mqtt_message_received(uint8_t* data, uint16_t size, void* pInputIdentifier)
{
    SOPC_ASSERT(NULL != pInputIdentifier);

    if (schedulerCtx.receptionBufferMQTT != NULL && size < SOPC_PUBSUB_BUFFER_SIZE)
    {
        memcpy(schedulerCtx.receptionBufferMQTT->data, data, size);
        SOPC_ReturnStatus status = SOPC_Buffer_SetPosition(schedulerCtx.receptionBufferMQTT, 0);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_Buffer_SetDataLength(schedulerCtx.receptionBufferMQTT, size);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = on_message_received((SOPC_PubSubConnection*) pInputIdentifier,
                                         (SOPC_PubSubState) SOPC_Atomic_Int_Get((int32_t*) &schedulerCtx.state),
                                         schedulerCtx.receptionBufferMQTT, schedulerCtx.targetConfig);
            SOPC_UNUSED_ARG(status);
        }
    }
}

static void on_socket_message_received(void* pInputIdentifier, SOPC_Socket sock)
{
    SOPC_ASSERT(NULL != pInputIdentifier);
    SOPC_SubScheduler_TransportCtx* transportCtx = pInputIdentifier;
    SOPC_ReturnStatus status = SOPC_Buffer_SetPosition(schedulerCtx.receptionBufferSockets, 0);
    if (SOPC_STATUS_OK != status)
    {
        return;
    }

    switch (transportCtx->protocol)
    {
    case SOPC_PubSubProtocol_UDP:
        status = SOPC_UDP_Socket_ReceiveFrom(sock, schedulerCtx.receptionBufferSockets);
        break;
    case SOPC_PubSubProtocol_ETH:
        status = SOPC_ETH_Socket_ReceiveFrom(sock, transportCtx->ethAddr, true, ETH_ETHERTYPE,
                                             schedulerCtx.receptionBufferSockets);
        if (SOPC_STATUS_OK == status)
        {
            // Set position after the ethernet header to reach the UADP encoded message
            status = SOPC_Buffer_SetPosition(schedulerCtx.receptionBufferSockets, ETHERNET_HEADER_SIZE);
        }
        break;
    default:
        SOPC_ASSERT(false && "Unexpected protocol for reception on socket");
        break;
    }

    // Write input
    if (SOPC_STATUS_OK == status)
    {
        status = on_message_received(transportCtx->connection,
                                     (SOPC_PubSubState) SOPC_Atomic_Int_Get((int32_t*) &schedulerCtx.state),
                                     schedulerCtx.receptionBufferSockets, schedulerCtx.targetConfig);
    }
}

static SOPC_ReturnStatus on_message_received(SOPC_PubSubConnection* pDecoderContext,
                                             SOPC_PubSubState state,
                                             SOPC_Buffer* buffer,
                                             SOPC_SubTargetVariableConfig* config)
{
    SOPC_ReturnStatus result = SOPC_STATUS_OK;

    if (NULL == pDecoderContext)
    {
        return SOPC_STATUS_INVALID_PARAMETERS;
    }

    if (SOPC_PubSubState_Operational == state)
    {
        /* TODO: have a more resilient behavior and avoid stopping the subscriber because of
         *  random bytes found on the network */
        SOPC_NetworkMessage_Error_Code errorCode = SOPC_Reader_Read_UADP(
            pDecoderContext, buffer, config, SOPC_SubScheduler_Get_Security_Infos, SOPC_UpdateDSMTimeout,
            SOPC_GetTargetVariableCtx, SOPC_SubScheduler_Is_Writer_SN_Newer);

        if (SOPC_NetworkMessage_Error_Code_InvalidParameters == errorCode)
        {
            set_new_state(SOPC_PubSubState_Error);
            result = SOPC_STATUS_NOK;
        }
        else if (SOPC_NetworkMessage_Error_Code_None != errorCode)
        {
            const char* name = SOPC_PubSubConnection_Get_Name(pDecoderContext);
            SOPC_Logger_TraceDebug(SOPC_LOG_MODULE_PUBSUB,
                                   "Failed to decode SUB message %s, SOPC_NetworkMessage_Error_Code is : 0x%08X",
                                   name ? name : "<NULL>", (unsigned) errorCode);
            result = SOPC_STATUS_OK;
        }
    }

    return result;
}

static void uninit_sub_scheduler_ctx(void)
{
    schedulerCtx.config = NULL;
    schedulerCtx.targetConfig = NULL;
    schedulerCtx.pStateCallback = NULL;

    SOPC_Logger_TraceInfo(SOPC_LOG_MODULE_PUBSUB, "Stop Subscriber thread");
    for (uint32_t i = 0; i < schedulerCtx.nbConnections; i++)
    {
        if (schedulerCtx.transport[i].fctClear != NULL)
        {
            schedulerCtx.transport[i].fctClear(&schedulerCtx.transport[i]);
        }
        SOPC_Logger_TraceInfo(SOPC_LOG_MODULE_PUBSUB,
                              "Transport context freed for connection #%" PRIu32 " (subscriber)", i);
    }
    schedulerCtx.mqttThreadEnabled = false;
    schedulerCtx.nbConnections = 0;
    schedulerCtx.nbSockets = 0;
    if (NULL != schedulerCtx.transport)
    {
        SOPC_Free(schedulerCtx.transport);
        schedulerCtx.transport = NULL;
    }
    if (NULL != schedulerCtx.sockArray)
    {
        SOPC_Free(schedulerCtx.sockArray);
        schedulerCtx.sockArray = NULL;
    }
    SOPC_Buffer_Delete(schedulerCtx.receptionBufferSockets);
    SOPC_Buffer_Delete(schedulerCtx.receptionBufferMQTT);
    schedulerCtx.receptionBufferSockets = NULL;
    schedulerCtx.receptionBufferMQTT = NULL;

    if (NULL != schedulerCtx.securityCtx)
    {
        size_t size = SOPC_Array_Size(schedulerCtx.securityCtx);
        for (size_t i = 0; i < size; i++)
        {
            SOPC_SubScheduler_Security_Pub_Ctx* ctx =
                SOPC_Array_Get(schedulerCtx.securityCtx, SOPC_SubScheduler_Security_Pub_Ctx*, i);
            SOPC_SubScheduler_Pub_Ctx_Clear(ctx);
            SOPC_Free(ctx);
        }
        SOPC_Array_Delete(schedulerCtx.securityCtx);
    }

    schedulerCtx.securityCtx = NULL;
    SOPC_Array_Delete(schedulerCtx.writerCtx);
    schedulerCtx.writerCtx = NULL;
    schedulerCtx.dsmSnGapCallback = NULL;
    schedulerCtx.minTimeoutSubMs = 0;

    /* MQTT clients have been destroyed, so their callbacks no longer use the timeout clock. */
    SOPC_HighRes_TimeReference_Delete(&schedulerCtx.timeoutClockReference);
    schedulerCtx.timeoutClockReference = NULL;
    if (SOPC_INVALID_MUTEX != schedulerCtx.timeoutMutex)
    {
        SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Clear(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
    }
}

// Free Arrays of SOPC_SubScheduler_Writer_Ctx
static void free_writer_ctx(void* data)
{
    SOPC_SubScheduler_Writer_Ctx* ctx = (SOPC_SubScheduler_Writer_Ctx*) data;
    if (NULL != ctx)
    {
        SOPC_HighRes_TimeReference_Delete(&ctx->timeout);
        SOPC_SubTargetVariable_TargetVariableCtx_Delete(&ctx->targetVariable);
    }
}

static SOPC_ReturnStatus init_sub_scheduler_ctx(SOPC_PubSubConfiguration* config,
                                                SOPC_SubTargetVariableConfig* targetConfig,
                                                SOPC_SubscriberStateChanged_Func* pStateChangedCb,
                                                SOPC_SubscriberDataSetMessageSNGap_Func dsmSnGapCb,
                                                SOPC_PubSub_OnFatalError* pSubDisconnectedCb)
{
    uint32_t nb_connections = SOPC_PubSubConfiguration_Nb_SubConnection(config);
    SOPC_ASSERT(nb_connections > 0);

    // Determine whether MQTT can run before starting any reception thread.
    for (uint32_t i = 0; i < nb_connections && !schedulerCtx.mqttThreadEnabled; i++)
    {
        SOPC_PubSubConnection* connection = SOPC_PubSubConfiguration_Get_SubConnection_At(config, i);
        const char* address = SOPC_PubSubConnection_Get_Address(connection);
        schedulerCtx.mqttThreadEnabled =
            NULL != address && SOPC_PubSubProtocol_MQTT == SOPC_PubSub_Protocol_From_URI(address);
    }

    SOPC_ReturnStatus status = SOPC_Mutex_Initialization(&schedulerCtx.timeoutMutex);
    SOPC_ASSERT(NULL == schedulerCtx.timeoutClockReference);
    if (SOPC_STATUS_OK == status)
    {
        schedulerCtx.timeoutClockReference = SOPC_HighRes_TimeReference_Create();
        status = (NULL != schedulerCtx.timeoutClockReference ? status : SOPC_STATUS_OUT_OF_MEMORY);
    }

    if (SOPC_STATUS_OK == status)
    {
        schedulerCtx.config = config;
        schedulerCtx.targetConfig = targetConfig;
        schedulerCtx.pStateCallback = pStateChangedCb;
        schedulerCtx.dsmSnGapCallback = dsmSnGapCb;

        schedulerCtx.receptionBufferSockets = SOPC_Buffer_Create(SOPC_PUBSUB_BUFFER_SIZE);
        status = (NULL != schedulerCtx.receptionBufferSockets ? status : SOPC_STATUS_OUT_OF_MEMORY);
    }

    if (SOPC_STATUS_OK == status)
    {
        schedulerCtx.receptionBufferMQTT = SOPC_Buffer_Create(SOPC_PUBSUB_BUFFER_SIZE);
        status = (NULL != schedulerCtx.receptionBufferMQTT ? status : SOPC_STATUS_OUT_OF_MEMORY);
    }

    if (SOPC_STATUS_OK == status)
    {
        // Allocate the subscriber scheduler context
        schedulerCtx.nbConnections = nb_connections;
        schedulerCtx.nbSockets = 0;
        schedulerCtx.transport = SOPC_Calloc(schedulerCtx.nbConnections, sizeof(SOPC_SubScheduler_TransportCtx));
        status = (NULL != schedulerCtx.transport ? status : SOPC_STATUS_OUT_OF_MEMORY);
    }

    if (SOPC_STATUS_OK == status)
    {
        schedulerCtx.securityCtx = SOPC_Array_Create(sizeof(SOPC_SubScheduler_Security_Pub_Ctx*),
                                                     SOPC_PUBSUB_MAX_PUBLISHER_PER_SCHEDULER, NULL);
        status = (NULL != schedulerCtx.securityCtx ? status : SOPC_STATUS_OUT_OF_MEMORY);
    }

    if (SOPC_STATUS_OK == status)
    {
        schedulerCtx.writerCtx = SOPC_Array_Create(sizeof(SOPC_SubScheduler_Writer_Ctx),
                                                   SOPC_PUBSUB_MAX_PUBLISHER_PER_SCHEDULER, &free_writer_ctx);
        status = (NULL != schedulerCtx.writerCtx ? status : SOPC_STATUS_OUT_OF_MEMORY);
    }

    // Initialize the subscriber scheduler context: create socket + associated Sub connection config
    for (uint32_t iIter = 0; iIter < nb_connections && SOPC_STATUS_OK == status; iIter++)
    {
        SOPC_PubSubConnection* connection = SOPC_PubSubConfiguration_Get_SubConnection_At(config, iIter);
        const SOPC_Conf_PublisherId* pubId = SOPC_PubSubConnection_Get_PublisherId(connection);

        if (SOPC_Null_PublisherId == pubId->type)
        {
            SOPC_ASSERT(SOPC_PubSubConnection_Nb_WriterGroup(connection) == 0);
            // SOPC_Null_PublisherId pubId => Subscriber connection case

            uint16_t nbReaderGroups = SOPC_PubSubConnection_Nb_ReaderGroup(connection);
            if (nbReaderGroups > 0)
            {
                schedulerCtx.transport[iIter].connection = connection;

                if (SOPC_STATUS_OK == status)
                {
                    // Parse connection multicast address
                    const char* address = SOPC_PubSubConnection_Get_Address(connection);

                    SOPC_PubSubProtocol_Type protocol = SOPC_PubSub_Protocol_From_URI(address);

                    SOPC_Socket_AddressInfo* udpAddrInfo = NULL;
                    size_t hostnameLength = 0;
                    size_t portIdx = 0;
                    size_t portLength = 0;
                    bool result = false;

                    switch (protocol)
                    {
                    case SOPC_PubSubProtocol_UDP:
                        result = SOPC_PubSubHelpers_ParseAddressUDP(address, &udpAddrInfo);
                        status = (result ? status : SOPC_STATUS_INVALID_PARAMETERS);

                        // Create reception socket
                        if (SOPC_STATUS_OK == status)
                        {
                            schedulerCtx.transport[iIter].fctClear = &SOPC_SubScheduler_CtxUdp_Clear;
                            schedulerCtx.transport[iIter].protocol = SOPC_PubSubProtocol_UDP;

                            schedulerCtx.nbSockets++;
                            status = SOPC_UDP_Socket_CreateToReceive(
                                udpAddrInfo, SOPC_PubSubConnection_Get_InterfaceName(connection), true, true,
                                &schedulerCtx.transport[iIter].sock);
                        }
                        else
                        {
                            status = SOPC_STATUS_INVALID_PARAMETERS;
                        }

                        SOPC_Socket_AddrInfoDelete(&udpAddrInfo);
                        break;
                    case SOPC_PubSubProtocol_MQTT:
                        result = SOPC_Helper_URI_ParseUri_WithPrefix(MQTT_PREFIX, address, &hostnameLength, &portIdx,
                                                                     &portLength);
                        status = (result ? status : SOPC_STATUS_INVALID_PARAMETERS);

                        SOPC_PubSubConfiguration_Set_FatalError_Callback(connection, pSubDisconnectedCb);
                        if (SOPC_STATUS_OK == status)
                        {
                            SOPC_ASSERT(nbReaderGroups <= MQTT_LIB_MAX_NB_TOPIC_NAME);
                            // nbTopic == nbReaderGroups
                            ro_string_t* topic = create_mqtt_topics_from_ReaderGroups(connection);

                            status = SOPC_MQTT_Create_Client(&schedulerCtx.transport[iIter].mqttClient);
                            if (SOPC_STATUS_OK != status)
                            {
                                SOPC_Free(topic);
                                SOPC_Logger_TraceError(SOPC_LOG_MODULE_PUBSUB,
                                                       "Not enough space to allocate mqttClient");
                            }
                            else
                            {
                                status = SOPC_MQTT_InitializeAndConnect_Client(
                                    schedulerCtx.transport[iIter].mqttClient, &address[strlen(MQTT_PREFIX)],
                                    SOPC_PubSubConnection_Get_MqttUsername(connection),
                                    SOPC_PubSubConnection_Get_MqttPassword(connection), topic, nbReaderGroups,
                                    on_mqtt_message_received,
                                    SOPC_PubSubConfiguration_Get_FatalError_Callback(connection),
                                    schedulerCtx.transport[iIter].connection);

                                schedulerCtx.transport[iIter].fctClear = SOPC_SubScheduler_CtxMqtt_Clear;
                                schedulerCtx.transport[iIter].protocol = SOPC_PubSubProtocol_MQTT;
                                schedulerCtx.transport[iIter].sock = SOPC_INVALID_SOCKET;
                                schedulerCtx.transport[iIter].mqttTopics = topic;

                                if (SOPC_STATUS_OK != status)
                                {
                                    SOPC_Logger_TraceError(
                                        SOPC_LOG_MODULE_PUBSUB,
                                        "Subscriber MQTT configuration failed: check if topic is set");
                                }
                            }
                        }
                        break;
                    case SOPC_PubSubProtocol_ETH:
                        // Note: configured as multicast and without source address check
                        status = SOPC_ETH_Socket_CreateReceiveAddressInfo(
                            SOPC_PubSubConnection_Get_InterfaceName(connection), true, address + strlen(ETH_PREFIX),
                            NULL, &schedulerCtx.transport[iIter].ethAddr);

                        // Create reception socket
                        if (SOPC_STATUS_OK == status)
                        {
                            status = SOPC_ETH_Socket_CreateToReceive(schedulerCtx.transport[iIter].ethAddr, true,
                                                                     &schedulerCtx.transport[iIter].sock);
                        }

                        if (SOPC_STATUS_OK == status)
                        {
                            schedulerCtx.transport[iIter].fctClear = &SOPC_SubScheduler_CtxEth_Clear;
                            schedulerCtx.transport[iIter].protocol = SOPC_PubSubProtocol_ETH;
                            schedulerCtx.nbSockets++;
                        }
                        else
                        {
                            SOPC_Logger_TraceError(
                                SOPC_LOG_MODULE_PUBSUB,
                                "error configuring the Subscriber Ethernet socket: check it is run in SUDO mode, "
                                "check address format is only with hyphens and zero-terminated.");
                            /* Call uninit because at least one error */
                            SOPC_SubScheduler_CtxEth_Clear(&schedulerCtx.transport[iIter]);
                        }
                        break;
                    case SOPC_PubSubProtocol_UNKOWN:
                    default:
                        status = SOPC_STATUS_INVALID_PARAMETERS;
                    }
                }
            }

            if (SOPC_STATUS_OK == status)
            {
                // Timeout can take values between [1, 500] ms.
                // This time will define the maximum time sub socket manager thread could take to stop
                double minTimeout = 500.0;
                // add security context
                uint16_t nbGroup = SOPC_PubSubConnection_Nb_ReaderGroup(connection);
                status = (nbGroup > 0 ? status : SOPC_STATUS_INVALID_PARAMETERS);
                for (uint16_t rg_i = 0; rg_i < nbGroup && SOPC_STATUS_OK == status; rg_i++)
                {
                    const SOPC_ReaderGroup* group = SOPC_PubSubConnection_Get_ReaderGroup_At(connection, rg_i);
                    SOPC_SubScheduler_Add_Security_Ctx(group);
                    uint8_t nbReaders = SOPC_ReaderGroup_Nb_DataSetReader(group);
                    status = (nbReaders > 0 ? status : SOPC_STATUS_INVALID_PARAMETERS);
                    const SOPC_Conf_PublisherId* dsmPubId = SOPC_ReaderGroup_Get_PublisherId(group);
                    for (uint8_t r_i = 0; r_i < nbReaders && SOPC_STATUS_OK == status; r_i++)
                    {
                        SOPC_DataSetReader* reader = SOPC_ReaderGroup_Get_DataSetReader_At(group, r_i);
                        const double timeout = SOPC_DataSetReader_Get_ReceiveTimeout(reader);
                        SOPC_SubScheduler_Init_Writer_Ctx(dsmPubId, timeout, reader);
                        minTimeout = (timeout < minTimeout ? timeout : minTimeout);
                    }
                }
                if (minTimeout > 1)
                {
                    schedulerCtx.minTimeoutSubMs = (uint32_t)(minTimeout);
                }
                else
                {
                    schedulerCtx.minTimeoutSubMs = 1;
                }
            }
        }
    }

    if (SOPC_STATUS_OK != status)
    {
        uninit_sub_scheduler_ctx();
    }

    return status;
}

bool SOPC_SubScheduler_Start(SOPC_PubSubConfiguration* config,
                             SOPC_SubTargetVariableConfig* targetConfig,
                             SOPC_SubscriberStateChanged_Func* pStateChangedCb,
                             SOPC_SubscriberDataSetMessageSNGap_Func dsmSnGapCb,
                             SOPC_PubSub_OnFatalError* pSubDisconnectedCb,
                             int threadPriority)
{
    SOPC_Helper_Endianness_Check();

    if (NULL == config || NULL == targetConfig)
    {
        return false;
    }

    if (true == SOPC_Atomic_Int_Get(&schedulerCtx.isStarted) ||
        true == SOPC_Atomic_Int_Get(&schedulerCtx.processingStartStop))
    {
        return false;
    }
    else
    {
        SOPC_Atomic_Int_Set(&schedulerCtx.processingStartStop, true);
    }

    uint32_t nb_connections = SOPC_PubSubConfiguration_Nb_SubConnection(config);
    bool result = nb_connections > 0;

    if (result)
    {
        // Prepare connections context: socket creation & connection config context
        SOPC_ReturnStatus status =
            init_sub_scheduler_ctx(config, targetConfig, pStateChangedCb, dsmSnGapCb, pSubDisconnectedCb);
        if (SOPC_STATUS_OK == status)
        {
            SOPC_ASSERT(schedulerCtx.nbConnections <= UINT16_MAX);
            // Run the socket manager with the context
            result = SOPC_SubScheduler_Start_Sockets(threadPriority);
            if (!result)
            {
                uninit_sub_scheduler_ctx();
            }
        }
        else
        {
            result = false;
        }
    }

    if (result)
    {
        SOPC_Atomic_Int_Set(&schedulerCtx.isStarted, true);
        set_new_state(SOPC_PubSubState_Operational);
    }

    SOPC_Atomic_Int_Set(&schedulerCtx.processingStartStop, false);

    return result;
}

void SOPC_SubScheduler_Stop(void)
{
    if (false == SOPC_Atomic_Int_Get(&schedulerCtx.isStarted) ||
        true == SOPC_Atomic_Int_Get(&schedulerCtx.processingStartStop))
    {
        return;
    }

    // true because isStarted is false
    SOPC_ASSERT(schedulerCtx.nbConnections > 0);
    SOPC_Atomic_Int_Set(&schedulerCtx.processingStartStop, true);
    SOPC_Sub_SocketsMgr_Clear();
    set_new_state(SOPC_PubSubState_Disabled);
    uninit_sub_scheduler_ctx();

    SOPC_Atomic_Int_Set(&schedulerCtx.isStarted, false);
    SOPC_Atomic_Int_Set(&schedulerCtx.processingStartStop, false);
}

bool SOPC_SubScheduler_ResetSequenceNumber(const SOPC_Conf_PublisherId* pubId,
                                           const uint16_t groupId,
                                           const uint16_t writerId)
{
    bool result = false;
    if (NULL != pubId)
    {
        SOPC_SubScheduler_Writer_Ctx* writerCtx = findWriterContext(pubId, groupId, writerId);
        if (NULL != writerCtx)
        {
            SOPC_Atomic_Int_Set(&writerCtx->dataSetMessageSequenceNumber, 0);
            result = true;
        }
    }
    return result;
}

/**
 *  This function is called periodically by subscriber reception thread to
 * check if some DSM are in timeout.
 * @param param Not used.
 */
static uint32_t SOPC_Sub_TimeoutCheck(void* param)
{
    SOPC_UNUSED_ARG(param);
    uint32_t nextMinTimeoutMs = UINT32_MAX;

    const size_t nbCtx = SOPC_Array_Size(schedulerCtx.writerCtx);
    for (size_t i = 0; i < nbCtx && SOPC_Atomic_Int_Get((int32_t*) &schedulerCtx.state) == SOPC_PubSubState_Operational;
         i++)
    {
        SOPC_SubScheduler_Writer_Ctx* ctx = SOPC_Array_Get_Ptr(schedulerCtx.writerCtx, i);
        SOPC_ASSERT(NULL != ctx);

        /* Read the DSM mode and check its deadline under the same mutex as message reception.
         * Commit the Error transition while still locked: a newly received message must not
         * be overwritten by a timeout computed from an older deadline. */
        SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Lock(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
        const bool isOperational = SOPC_PubSubState_Operational == ctx->connectionMode;
        int64_t delta_us = 0;
        bool timedOut = false;
        if (isOperational)
        {
            SOPC_HighRes_TimeReference_GetTime(schedulerCtx.timeoutClockReference);
            delta_us = SOPC_HighRes_TimeReference_DeltaUs(schedulerCtx.timeoutClockReference, ctx->timeout);
            if (delta_us <= 0)
            {
                ctx->connectionMode = SOPC_PubSubState_Error;
                timedOut = true;
            }
        }
        mutexStatus = SOPC_Mutex_Unlock(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);

        if (isOperational)
        {
            if (timedOut)
            {
                if (ctx->pubId.type == SOPC_UInteger_PublisherId)
                {
                    SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_PUBSUB,
                                             "# Timeout on Sub (pubId=%" PRIu64 ", groupId=%" PRIu16
                                             ", writerId=%" PRIu16 ")",
                                             ctx->pubId.data.uint, ctx->groupId, ctx->writerId);
                }
                else if (ctx->pubId.type == SOPC_String_PublisherId)
                {
                    SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_PUBSUB,
                                             "# Timeout on Sub (pubId=%s, groupId=%" PRIu16 ", writerId=%" PRIu16 ")",
                                             SOPC_String_GetRawCString(&ctx->pubId.data.string), ctx->groupId,
                                             ctx->writerId);
                }
                else
                {
                    SOPC_Logger_TraceWarning(SOPC_LOG_MODULE_PUBSUB,
                                             "# Timeout on Sub (pubId=<NULL>, groupId=%" PRIu16 ", writerId=%" PRIu16
                                             ")",
                                             ctx->groupId, ctx->writerId);
                }
                SOPC_SubScheduler_NotifyDsmStateChanged(ctx, SOPC_PubSubState_Error);
            }
            else
            {
                int64_t delta_ms = delta_us / 1000;
                // Check if this the smaller period of time to reach next timeout, then update next timeout
                // evaluation.
                if (delta_ms < UINT32_MAX && (uint32_t) delta_ms < nextMinTimeoutMs)
                {
                    nextMinTimeoutMs = (uint32_t) delta_ms;
                }
            }
        }
    }
    return nextMinTimeoutMs;
}

/*
  precondition :
   - call init_sub_scheduler_ctx
   - schedulerCtx.sockArray is non NULL
*/
static bool SOPC_SubScheduler_Start_Sockets(int threadPriority)
{
    SOPC_ASSERT(NULL == schedulerCtx.sockArray);

    uint16_t nb_socket = schedulerCtx.nbSockets;
    schedulerCtx.sockArray = SOPC_Calloc(nb_socket, sizeof(*schedulerCtx.sockArray));
    if (NULL == schedulerCtx.sockArray)
    {
        SOPC_Free(schedulerCtx.sockArray);
        return false;
    }
    uint16_t sockIdx = 0;

    /* TODO: this is not the socket creation step,
     *  socket are already stored in the transport context,
     *  array length should be size_t,
     *  -> remove this code, only sockets_mgr use these arrays, and it only borrows them */
    // Initialize the subscriber scheduler context: create socket + associated Sub connection config
    for (uint32_t iIter = 0; iIter < schedulerCtx.nbConnections; iIter++)
    {
        if (SOPC_PubSubProtocol_UDP == schedulerCtx.transport[iIter].protocol ||
            SOPC_PubSubProtocol_ETH == schedulerCtx.transport[iIter].protocol)
        {
            schedulerCtx.sockArray[sockIdx] = schedulerCtx.transport[iIter].sock;
            sockIdx++;
        }
    }

    SOPC_ASSERT(nb_socket == sockIdx);
    SOPC_Sub_Sockets_Timeout timeout = {
        .callback = &SOPC_Sub_TimeoutCheck, .pContext = NULL, .period_ms = schedulerCtx.minTimeoutSubMs};
    SOPC_Sub_SocketsMgr_Initialize((void*) schedulerCtx.transport, sizeof(*schedulerCtx.transport),
                                   schedulerCtx.sockArray, nb_socket, on_socket_message_received, &timeout,
                                   threadPriority);

    return true;
}

static void SOPC_SubScheduler_CtxUdp_Clear(SOPC_SubScheduler_TransportCtx* ctx)
{
    SOPC_UDP_Socket_Close(&(ctx->sock));
}

static void SOPC_SubScheduler_CtxMqtt_Clear(SOPC_SubScheduler_TransportCtx* ctx)
{
    SOPC_MQTT_Release_Client(ctx->mqttClient);
    SOPC_Free(ctx->mqttTopics);
    ctx->mqttTopics = NULL;
}

static void SOPC_SubScheduler_CtxEth_Clear(SOPC_SubScheduler_TransportCtx* ctx)
{
    SOPC_ETH_Socket_Close(&(ctx->sock));
    SOPC_Free(ctx->ethAddr);
    ctx->ethAddr = NULL;
}

static void SOPC_SubScheduler_Init_Writer_Ctx(const SOPC_Conf_PublisherId* pubId,
                                              double timeoutIntervalMs,
                                              const SOPC_DataSetReader* reader)
{
    SOPC_ASSERT(NULL != pubId);

    bool found = false;
    const size_t size = SOPC_Array_Size(schedulerCtx.writerCtx);
    const uint16_t writerId = SOPC_DataSetReader_Get_DataSetWriterId(reader);
    const SOPC_ReaderGroup* group = SOPC_DataSetReader_Get_ReaderGroup(reader);
    const uint16_t groupId = SOPC_ReaderGroup_Get_GroupId(group);
    for (size_t i = 0; i < size && !found; i++)
    {
        const SOPC_SubScheduler_Writer_Ctx* ctx = SOPC_Array_Get_Ptr(schedulerCtx.writerCtx, i);
        // Note that if writerId is zero, we want to store all elements since the order is used
        // for the same PubId in that case.
        SOPC_ReturnStatus status = SOPC_Helper_PublisherId_Compare(&ctx->pubId, pubId, &found);
        SOPC_ASSERT(SOPC_STATUS_OK == status);
        found &= writerId != 0 && ctx->writerId == writerId && ctx->groupId == groupId;
    }

    if (!found)
    {
        SOPC_SubScheduler_Writer_Ctx ctx;

        ctx.pubId = *pubId;
        ctx.writerId = writerId;
        ctx.groupId = groupId;
        ctx.dataSetMessageSequenceNumberSet = false;
        ctx.dataSetMessageSequenceNumber = 0;
        ctx.connectionMode = SOPC_PubSubState_Disabled;
        ctx.timeout = NULL; // Initially null to allow distinction between "timeout" and "NoCommunication"
        ctx.timeoutIntervalMs = timeoutIntervalMs;
        ctx.targetVariable = SOPC_SubTargetVariable_TargetVariablesCtx_Create(reader);
        SOPC_ASSERT(NULL != ctx.targetVariable);
        bool res = SOPC_Array_Append(schedulerCtx.writerCtx, ctx);
        SOPC_ASSERT(res);
    }
}

/* Return writer context identified by tuple [pubId, groupId, writerId], NULL if no writerContext has been found */
static SOPC_SubScheduler_Writer_Ctx* findWriterContext(const SOPC_Conf_PublisherId* pubId,
                                                       const uint16_t groupId,
                                                       const uint16_t writerId)
{
    SOPC_ASSERT(NULL != pubId);
    size_t size = SOPC_Array_Size(schedulerCtx.writerCtx);
    SOPC_SubScheduler_Writer_Ctx* ctx = NULL;
    for (size_t i = 0; i < size; i++)
    {
        ctx = SOPC_Array_Get_Ptr(schedulerCtx.writerCtx, i);
        if (ctx->pubId.type == pubId->type && ctx->writerId == writerId && ctx->groupId == groupId)
        {
            bool find = false;
            SOPC_ReturnStatus status = SOPC_Helper_PublisherId_Compare(&ctx->pubId, pubId, &find);
            SOPC_ASSERT(SOPC_STATUS_OK == status);
            if (find)
            {
                return ctx;
            }
        }
    }
    return NULL;
}

static bool SOPC_SubScheduler_CheckDsmSequenceNumber(SOPC_SubScheduler_Writer_Ctx* ctx,
                                                     uint16_t receivedSN,
                                                     bool mqttThreadEnabled)
{
    if (mqttThreadEnabled)
    {
        SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Lock(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
    }

    const uint16_t previousSN = (uint16_t) SOPC_Atomic_Int_Get(&ctx->dataSetMessageSequenceNumber);
    const bool isNewer =
        !ctx->dataSetMessageSequenceNumberSet || SOPC_Is_UInt16_Sequence_Number_Newer(receivedSN, previousSN);
    if (isNewer)
    {
        SOPC_Atomic_Int_Set(&ctx->dataSetMessageSequenceNumber, (int32_t) receivedSN);
        ctx->dataSetMessageSequenceNumberSet = true;
    }

    if (mqttThreadEnabled)
    {
        SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Unlock(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
    }

    if (!isNewer && NULL != schedulerCtx.dsmSnGapCallback)
    {
        schedulerCtx.dsmSnGapCallback(ctx->pubId, ctx->groupId, ctx->writerId, previousSN, receivedSN);
    }
    return isNewer;
}

// Returns true if the sequence number is newer
static bool SOPC_SubScheduler_Is_Writer_SN_Newer(const SOPC_Conf_PublisherId* pubId,
                                                 const uint16_t groupId,
                                                 const uint16_t writerId,
                                                 const uint16_t receivedSN)
{
    SOPC_ASSERT(NULL != pubId);
    SOPC_SubScheduler_Writer_Ctx* ctx = findWriterContext(pubId, groupId, writerId);
    return NULL != ctx && SOPC_SubScheduler_CheckDsmSequenceNumber(ctx, receivedSN, schedulerCtx.mqttThreadEnabled);
}

static SOPC_TargetVariableCtx* SOPC_GetTargetVariableCtx(const SOPC_Conf_PublisherId* pubId,
                                                         const uint16_t groupId,
                                                         const uint16_t writerId)
{
    SOPC_ASSERT(NULL != pubId);

    SOPC_SubScheduler_Writer_Ctx* ctx = findWriterContext(pubId, groupId, writerId);
    if (NULL != ctx)
    {
        return ctx->targetVariable;
    }
    else
    {
        return NULL;
    }
}

static void SOPC_UpdateDSMTimeout(const SOPC_Conf_PublisherId* pubId, const uint16_t groupId, const uint16_t writerId)
{
    SOPC_ASSERT(NULL != pubId);
    SOPC_SubScheduler_Writer_Ctx* ctx = findWriterContext(pubId, groupId, writerId);
    if (NULL != ctx)
    {
        // Create or restart timeout, including the shared clock and per-DSM timeout update.
        SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Lock(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
        SOPC_ASSERT(NULL != schedulerCtx.timeoutClockReference);
        SOPC_HighRes_TimeReference_GetTime(schedulerCtx.timeoutClockReference);
        SOPC_HighRes_TimeReference_AddSynchedDuration(schedulerCtx.timeoutClockReference,
                                                      (uint64_t) ctx->timeoutIntervalMs * 1000, -1);
        if (NULL == ctx->timeout)
        {
            ctx->timeout = SOPC_HighRes_TimeReference_Create();
        }
        const bool timeoutUpdated = NULL != ctx->timeout;
        bool becameOperational = false;
        if (timeoutUpdated)
        {
            SOPC_HighRes_TimeReference_Copy(ctx->timeout, schedulerCtx.timeoutClockReference);
            if (SOPC_PubSubState_Operational != ctx->connectionMode)
            {
                ctx->connectionMode = SOPC_PubSubState_Operational;
                becameOperational = true;
            }
        }
        mutexStatus = SOPC_Mutex_Unlock(&schedulerCtx.timeoutMutex);
        SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);

        // Do not invoke the application state callback while holding the timeout mutex.
        if (becameOperational)
        {
            SOPC_SubScheduler_NotifyDsmStateChanged(ctx, SOPC_PubSubState_Operational);
        }
    }
}

/********************************************************************************************************
 * SUBSCRIBER SECURITY CONTEXT
 * Implementation
 ********************************************************************************************************/

static SOPC_SubScheduler_Security_Pub_Ctx* SOPC_SubScheduler_Get_Security_Pub_Ctx(const SOPC_Conf_PublisherId pubId)
{
    // get keys
    size_t size = SOPC_Array_Size(schedulerCtx.securityCtx);
    for (size_t i = 0; i < size; i++)
    {
        SOPC_SubScheduler_Security_Pub_Ctx* ctx =
            SOPC_Array_Get(schedulerCtx.securityCtx, SOPC_SubScheduler_Security_Pub_Ctx*, i);

        bool found = false;
        SOPC_ReturnStatus status = SOPC_Helper_PublisherId_Compare(&ctx->pubId, &pubId, &found);
        SOPC_ASSERT(SOPC_STATUS_OK == status);
        if (found)
        {
            return ctx;
        }
    }
    return NULL;
}

static SOPC_PubSub_SecurityStatus SOPC_SubScheduler_Get_Security_Infos(uint32_t tokenId,
                                                                       const SOPC_Conf_PublisherId pubId,
                                                                       uint16_t writerGroupId,
                                                                       SOPC_PubSub_SecurityType** security)
{
    if (security == NULL || *security != NULL)
    {
        return SOPC_PUBSUB_STATUS_SECURITY_INVALID_PARAMETERS;
    }
    SOPC_SubScheduler_Security_Pub_Ctx* pubCtx = SOPC_SubScheduler_Get_Security_Pub_Ctx(pubId);
    if (NULL == pubCtx)
    {
        // no security context associated to this publisher
        // bad configuration or message not for this subscriber
        return SOPC_PUBSUB_STATUS_SECURITY_NO_CONTEXT_PUBLISHER;
    }
    SOPC_SubScheduler_Security_Reader_Ctx* readerCtx = SOPC_SubScheduler_Pub_Ctx_Get_Reader_Ctx(pubCtx, writerGroupId);
    if (NULL == readerCtx)
    {
        // no security context associated to this writer group
        // bad configuration or message not for this subscriber
        return SOPC_PUBSUB_STATUS_SECURITY_NO_CONTEXT_WRITER_GROUP;
    }

    SOPC_PubSub_SecurityStatus status = SOPC_PUBSUB_STATUS_SECURITY_OK;

    /* Check the validity of the request. */

    /* Keys is not set or new token id used by this publisher */
    if (NULL == readerCtx->security.groupKeys || tokenId > readerCtx->security.groupKeys->tokenId)
    {
        SOPC_PubSubSKS_Keys* keys = NULL;
        SOPC_PubSubSKS_GetUpdateSecurityKeys(readerCtx->security.securityGroupId, tokenId, &keys);
        if (NULL != keys && tokenId == keys->tokenId)
        {
            if (schedulerCtx.mqttThreadEnabled)
            {
                SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Lock(&schedulerCtx.timeoutMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
            }
            SOPC_PubSubSKS_Keys_Delete(readerCtx->security.groupKeys);
            SOPC_Free(readerCtx->security.groupKeys);
            readerCtx->security.groupKeys = keys;
            readerCtx->security.sequenceNumberSet = false;
            if (schedulerCtx.mqttThreadEnabled)
            {
                SOPC_ReturnStatus mutexStatus = SOPC_Mutex_Unlock(&schedulerCtx.timeoutMutex);
                SOPC_ASSERT(SOPC_STATUS_OK == mutexStatus);
            }
        }
        else
        {
            if (NULL == keys)
            {
                status = SOPC_PUBSUB_STATUS_SECURITY_NO_KEYS;
            }
            else if (keys->tokenId < tokenId)
            {
                // SKS send keys are older than message keys.
                status = SOPC_PUBSUB_STATUS_SECURITY_SKS_KEYS_OLDER;
            }
            else // keys->tokenId > tokenId
            {
                // SKS send newer keys than message keys.
                status = SOPC_PUBSUB_STATUS_SECURITY_SKS_KEYS_NEWER;
            }
            SOPC_PubSubSKS_Keys_Delete(keys);
            SOPC_Free(keys);
            SOPC_Logger_TraceInfo(SOPC_LOG_MODULE_PUBSUB,
                                  "# Error: Subscriber cannot retrieve Security Keys for Publisher %" PRIu64
                                  " and token %" PRIu32 ". \n",
                                  pubId.data.uint, tokenId);
        }
    }
    else if (tokenId < readerCtx->security.groupKeys->tokenId && SOPC_PUBSUB_SKS_CURRENT_TOKENID != tokenId)
    {
        // this token id is too old and is not current token id (0 value). The message is not managed
        status = SOPC_PUBSUB_STATUS_SECURITY_OLD_TOKEN_ID;
    }
    else
    {
        // this token is still used
    }

    if (SOPC_PUBSUB_STATUS_SECURITY_OK == status)
    {
        *security = &readerCtx->security;
    }

    return status;
}

static void SOPC_SubScheduler_Add_Security_Ctx(const SOPC_ReaderGroup* group)
{
    SOPC_ASSERT(NULL != group);
    if (SOPC_SecurityMode_Invalid == SOPC_ReaderGroup_Get_SecurityMode(group) ||
        SOPC_SecurityMode_None == SOPC_ReaderGroup_Get_SecurityMode(group))
    {
        // security context not needed
        return;
    }

    SOPC_ASSERT(NULL != schedulerCtx.securityCtx);

    // Create a new sub security context for each publisher id managed by this reader group
    const SOPC_Conf_PublisherId* pubId = SOPC_ReaderGroup_Get_PublisherId(group);
    SOPC_ASSERT(NULL != pubId); // Reader without publisher id are not managed

    // check the publisher id is already registered.
    SOPC_SubScheduler_Security_Pub_Ctx* pubCtx = SOPC_SubScheduler_Get_Security_Pub_Ctx(*pubId);

    if (NULL == pubCtx)
    {
        // not found, create a new one
        pubCtx = SOPC_SubScheduler_Pub_Ctx_Create(pubId);
        if (NULL != pubCtx)
        {
            SOPC_UNUSED_RESULT(SOPC_Array_Append(schedulerCtx.securityCtx, pubCtx));
        }
    }

    if (NULL != pubCtx)
    {
        // check if the writer group is already registered.
        uint16_t writerGroupId = SOPC_ReaderGroup_Get_GroupId(group);
        SOPC_SubScheduler_Security_Reader_Ctx* readerCtx =
            SOPC_SubScheduler_Pub_Ctx_Get_Reader_Ctx(pubCtx, writerGroupId);

        if (NULL == readerCtx)
        {
            // not found, create a new one
            readerCtx =
                SOPC_SubScheduler_Reader_Ctx_Create(pubId, writerGroupId, SOPC_ReaderGroup_Get_SecurityGroupId(group),
                                                    SOPC_ReaderGroup_Get_SecurityMode(group));
            if (NULL != readerCtx)
            {
                SOPC_UNUSED_RESULT(SOPC_Array_Append(pubCtx->readers, readerCtx));
            }
        }
    }
}

static void SOPC_SubScheduler_Pub_Ctx_Clear(SOPC_SubScheduler_Security_Pub_Ctx* ctx)
{
    size_t size = SOPC_Array_Size(ctx->readers);
    for (size_t i = 0; i < size; i++)
    {
        SOPC_SubScheduler_Security_Reader_Ctx* readerCtx =
            SOPC_Array_Get(ctx->readers, SOPC_SubScheduler_Security_Reader_Ctx*, i);
        SOPC_PubSub_Security_Clear(&readerCtx->security);
        SOPC_Free(readerCtx);
    }
    SOPC_Array_Delete(ctx->readers);
    ctx->readers = NULL;
}

static SOPC_SubScheduler_Security_Reader_Ctx* SOPC_SubScheduler_Reader_Ctx_Create(const SOPC_Conf_PublisherId* pubId,
                                                                                  uint16_t writerGroupId,
                                                                                  const char* securityGroupId,
                                                                                  SOPC_SecurityMode_Type mode)
{
    SOPC_SubScheduler_Security_Reader_Ctx* ctx = SOPC_Calloc(1, sizeof(SOPC_SubScheduler_Security_Reader_Ctx));
    if (NULL == ctx)
    {
        return NULL;
    }
    // Init Key
    SOPC_ASSERT(NULL != pubId);
    ctx->writerGroupId = writerGroupId;

    // Init Security Infos
    SOPC_ASSERT(SOPC_SecurityMode_Invalid != mode && SOPC_SecurityMode_None != mode);
    ctx->security.securityGroupId = SOPC_strdup(securityGroupId);
    ctx->security.mode = mode;
    ctx->security.sequenceNumber = 0;
    ctx->security.sequenceNumberMutex = schedulerCtx.mqttThreadEnabled ? &schedulerCtx.timeoutMutex : NULL;
    ctx->security.groupKeys = NULL;
    ctx->security.provider = SOPC_CryptoProvider_CreatePubSub(SOPC_PUBSUB_SECURITY_POLICY);
    if (NULL == ctx->security.provider || NULL == ctx->security.securityGroupId)
    {
        SOPC_PubSub_Security_Clear(&ctx->security);
        SOPC_Free(ctx);
        ctx = NULL;
    }
    return ctx;
}

static SOPC_SubScheduler_Security_Reader_Ctx* SOPC_SubScheduler_Pub_Ctx_Get_Reader_Ctx(
    SOPC_SubScheduler_Security_Pub_Ctx* pubCtx,
    uint16_t writerGroupId)
{
    SOPC_ASSERT(NULL != pubCtx);
    size_t size = SOPC_Array_Size(pubCtx->readers);
    for (size_t i = 0; i < size; i++)
    {
        SOPC_SubScheduler_Security_Reader_Ctx* readerCtx =
            SOPC_Array_Get(pubCtx->readers, SOPC_SubScheduler_Security_Reader_Ctx*, i);
        SOPC_ASSERT(NULL != readerCtx);
        if (readerCtx->writerGroupId == writerGroupId)
        {
            return readerCtx;
        }
    }
    return NULL;
}

static SOPC_SubScheduler_Security_Pub_Ctx* SOPC_SubScheduler_Pub_Ctx_Create(const SOPC_Conf_PublisherId* pubId)
{
    SOPC_ASSERT(NULL != pubId);

    SOPC_SubScheduler_Security_Pub_Ctx* ctx = SOPC_Calloc(1, sizeof(SOPC_SubScheduler_Security_Pub_Ctx));
    if (NULL == ctx)
    {
        return NULL;
    }
    ctx->pubId = *pubId;
    ctx->currentTokenId = 0;
    ctx->currentSequenceNumber = 0;
    ctx->readers =
        SOPC_Array_Create(sizeof(SOPC_SubScheduler_Security_Reader_Ctx*), SOPC_PUBSUB_MAX_MESSAGE_PER_PUBLISHER, NULL);
    if (NULL == ctx->readers)
    {
        SOPC_Free(ctx);
        ctx = NULL;
    }
    return ctx;
}
