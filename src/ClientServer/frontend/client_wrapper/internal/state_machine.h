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
 * \brief The state machine of the subscribing client.
 *
 * The machine handles:
 * - Toolkit configuration,
 * - SecureChannel and Session creation,
 * - Creation of the Subscription,
 * - Creation of the MonitoredItems,
 * - A number of PublishRequest.
 *
 * The machine starts in the init state. It shall be configured with a call to SOPC_StaMac_ConfigureMachine(),
 * which configures the Toolkit. TheSOPC_StaMac_EventDispatcher() shall be called on the state machine from the callback
 * given to ::SOPC_Toolkit_Initialize.
 *
 * The machine API is thread safe.
 *
 */

#ifndef STATE_MACHINE_H_
#define STATE_MACHINE_H_

/* Machine static parameters, MonitoredItem parameters */
#define MONIT_TIMESTAMPS_TO_RETURN OpcUa_TimestampsToReturn_Both
#define MONIT_QSIZE 10

#include <stdbool.h>

#include "sopc_builtintypes.h"
#include "sopc_singly_linked_list.h"
#include "sopc_types.h"

/**
  @brief
    The event passed to the connection SOPC_LibSub_EventCbk.
    Either an error or a valid response notification.
*/
typedef enum _SOPC_StaMac_ApplicativeEvent
{
    SOPC_StaMac_ApplicativeEvent_SendFailed,
    SOPC_StaMac_ApplicativeEvent_Response
} SOPC_StaMac_ApplicativeEvent;

/**
  @brief
    Callback for generic responses to a call to SOPC_StaMac_SendRequest().
  @param c_id
    The connection id on which the event happened
  @param event
    The type of the event:
    - SOPC_StaMac_ApplicativeEvent_SendFailed: the request was not sent and \p status holds the reason.
      In this case, response shall be NULL but the responseContext is valid.
      The underlying connection is about to be closed.
    - SOPC_StaMac_ApplicativeEvent_Response: the response pointer and the response context are valid
      and the \p status is Good.
  @param status
    The status code for the event
  @param response
    An (OpcUa_<MessageStruct>*) pointing to the OPC-UA response structure.
    This message is freed by the caller and should not be modified by the callback function.
  @param responseContext
    The requestContext given in SOPC_LibSub_AsyncSendRequestOnSession().
*/
typedef void SOPC_StaMac_EventCbk(uint32_t c_id,
                                  SOPC_StaMac_ApplicativeEvent event,
                                  SOPC_StatusCode status,
                                  const void* response,
                                  uintptr_t responseContext);

/* Machine states */
typedef enum
{
    stError, /* stError is both error and closed state */
    stInit,
    stActivating,
    stActivated,
    stCreatingSubscr,
    stCreatingMonIt,
    stDeletingMonIt,
    stDeletingSubscr,
    stClosingSession,
    stClosingChannel
} SOPC_StaMac_State;

/* Request types */
typedef enum
{
    SOPC_REQUEST_TYPE_UNKNOWN = 0,  /* Unknown Request */
    SOPC_REQUEST_TYPE_USER,         /* User Crafted Request */
    SOPC_REQUEST_TYPE_PUBLISH,      /* PublishRequest */
    SOPC_REQUEST_TYPE_SUBSCRIPTION, /* Other internally managed Subscription related request */
    SOPC_REQUEST_TYPE_GET_ENDPOINTS /* GetEndpointsRequest */
} SOPC_StaMac_RequestType;

/* Request scopes */
typedef enum
{
    SOPC_REQUEST_SCOPE_STATE_MACHINE, /** The request is part of the inner working of the state machine */
    SOPC_REQUEST_SCOPE_APPLICATION,   /** The request is issued by the applicative layer and the response
                                       *  will be forwarded to the generic event callback */
    SOPC_REQUEST_SCOPE_DISCOVERY      /** The request is a discovery request and shall not be
                                       *  processed by a StaMac */
} SOPC_StaMac_RequestScope;

/* Machine content is private to the implementation */
typedef struct SOPC_StaMac_Machine SOPC_StaMac_Machine;

typedef struct
{
    SOPC_StaMac_Machine* pSM;              /* The state machine that issued the request */
    uintptr_t appCtx;                      /* Application context, chosen outside of the state machine */
    SOPC_StaMac_RequestScope requestScope; /* Whether the request is started by the state machine or the applicative */
    SOPC_StaMac_RequestType requestType;   /* the type of request */
    bool isOrphan; /* True if removed from its connection but still referenced by the toolkit (set under configMutex).
                      Then the late response or failure event is ignored and frees the context. */
} SOPC_StaMac_ReqCtx;

/* Machine lifecycle */

/**
 * \brief Creates a new state machine, initialized in state stInit.
 *
 * \param iscConfig               The configuration identifier to use with this machine
 * \param reverseConfigIdx        If the reverse connection mechanism shall be used,
 *                                it shall be set with index of the reverse endpoint configuration.
 *                                Otherwise it shall be set to 0.
 * \param iCliId                  The client id of the machine, it shall be unique.
 * \param szPolicyId              Zero-terminated user identity policy id
 * \param szUsername              Zero-terminated username
 * \param szPassword              Zero-terminated password
 * \param pUserCertX509           X509 serialized certificate for X509IdentiyToken (DER format)
 * \param pUserKey                Serialized private key for X509IdentiyToken (PEM format)
 * \param iTokenTarget            Number of subscription tokens the server should always have
 * \param cbkGenericEvent         Callback for generic responses to a call to SOPC_LibSub_AsyncSendRequestOnSession()
 * \param userContext             Caller defined user context that could be retrieved or set using accessors
 * \param ppSM                    The returned machine, when successful
 *
 * \return SOPC_STATUS_OK when \p ppSM points to a pointer to a valid machine.
 *         In other cases, (*ppSM) is not modified.
 */
SOPC_ReturnStatus SOPC_StaMac_Create(uint32_t iscConfig,
                                     SOPC_ReverseEndpointConfigIdx reverseConfigIdx,
                                     uint32_t iCliId,
                                     const char* szPolicyId,
                                     const char* szUsername,
                                     const char* szPassword,
                                     const SOPC_SerializedCertificate* pUserCertX509,
                                     const SOPC_SerializedAsymmetricKey* pUserKey,
                                     uint32_t iTokenTarget,
                                     SOPC_StaMac_EventCbk* cbkGenericEvent,
                                     uintptr_t userContext,
                                     SOPC_StaMac_Machine** ppSM);

/**
 * \brief Deletes and deallocate the machine.
 *
 * \param ppSM               The state machine
 * \param pendingReqCtxList  The list receiving the request contexts (::SOPC_StaMac_ReqCtx) still pending.
 *                           The contexts are marked orphan and not freed because the toolkit still references them
 *                           until their response or failure event.
 *                           If a context cannot be appended, only this event frees the context.
 *                           NULL is only allowed if no request was sent.
 */
void SOPC_StaMac_Delete(SOPC_StaMac_Machine** ppSM, SOPC_SLinkedList* pendingReqCtxList);

/**
 * \brief Removes the pending requests of scope ::SOPC_REQUEST_SCOPE_APPLICATION from the machine, appends their
 *        application contexts to \p appCtxList and their request contexts (::SOPC_StaMac_ReqCtx) to \p reqCtxList.
 *        The request contexts are marked orphan and not freed because the toolkit still references them
 *        until their response or failure event.
 *
 * \param pSM         The state machine
 * \param appCtxList  The list receiving the application contexts (values of the list)
 * \param reqCtxList  The list receiving the request contexts (values of the list)
 *
 * \return SOPC_STATUS_OK in case of success, SOPC_STATUS_INVALID_PARAMETERS if a parameter is NULL,
 *         SOPC_STATUS_OUT_OF_MEMORY if a context could not be appended to \p appCtxList or to \p reqCtxList.
 *         For \p appCtxList, the request is then kept in the machine, or marked orphan if it cannot be kept.
 *         For \p reqCtxList, only the late event then frees the request context.
 */
SOPC_ReturnStatus SOPC_StaMac_PopApplicativeRequests(SOPC_StaMac_Machine* pSM,
                                                     SOPC_SLinkedList* appCtxList,
                                                     SOPC_SLinkedList* reqCtxList);

/**
 * \brief Creates a session asynchronously.
 *
 * The state machine will also create a subscription. See SOPC_StaMac_HasSubscription().
 *
 * See SOPC_ToolkitClient_AsyncActivateSession().
 * You shall call SOPC_StaMac_StopSession() to close the connection gracefully.
 */
SOPC_ReturnStatus SOPC_StaMac_StartSession(SOPC_StaMac_Machine* pSM);

/**
 * \brief Closes the session.
 *
 * If not SOPC_StaMac_IsConnected(), the machine is put in state stError.
 */
SOPC_ReturnStatus SOPC_StaMac_StopSession(SOPC_StaMac_Machine* pSM);

/**
 * \brief Closes the secure channel (shall only be used when session is not started)
 *
 * \note: Call is ignored if ::SOPC_StaMac_IsConnected() returns true
 */
void SOPC_StaMac_CloseChannel(SOPC_StaMac_Machine* pSM);

/**
 * \brief Stops the state machine with given error status (provided on connection closed notification)
 */
void SOPC_StaMac_StopsWithError(SOPC_StaMac_Machine* pSM, SOPC_StatusCode status);

/**
 * \brief Returns the current connection status, in case of connection closed returns the reason
 *        (Good if disconnection was requested)
 */
SOPC_StatusCode SOPC_StaMac_GetConnectionStatus(SOPC_StaMac_Machine* pSM);

/**
 * \brief Sends a request, wraps SOPC_ToolkitClient_AsyncSendRequestOnSession().
 *
 * The machine must be activated.
 *
 * \warning Every client request should be sent with this wrapper, so that the machine
 *          can recognize the response from the server.
 *
 * \param pSM           The state machine used to send request
 * \param requestStruct The structure of the request, see SOPC_ToolkitClient_AsyncSendRequestOnSession()
 * \param appCtx        An ID that will be given back through the call to the event handler.
 *                      The value 0 indicates "no ID".
 * \param requestScope  scope of the request (state machine or application)
 * \param requestType   type of the request
 */
SOPC_ReturnStatus SOPC_StaMac_SendRequest(SOPC_StaMac_Machine* pSM,
                                          void* requestStruct,
                                          uintptr_t appCtx,
                                          SOPC_StaMac_RequestScope requestScope,
                                          SOPC_StaMac_RequestType requestType);

/**
 * \brief Create subscription associated to the given state machine using the subscription request (new API)
 */
SOPC_ReturnStatus SOPC_StaMac_NewCreateSubscription(SOPC_StaMac_Machine* pSM,
                                                    OpcUa_CreateSubscriptionRequest* req,
                                                    uintptr_t userAppContext);

/**
 * \brief Retrieve the subscription parameters revised by the server (for non-NULL params only)
 */
SOPC_ReturnStatus SOPC_StaMac_GetSubscriptionRevisedParams(SOPC_StaMac_Machine* pSM,
                                                           uint32_t subscriptionId,
                                                           double* revisedPublishingInterval,
                                                           uint32_t* revisedLifetimeCount,
                                                           uint32_t* revisedMaxKeepAliveCount);

/*
 * \brief Set the number of tokens for the subscription associated to the given state machine
 */
SOPC_ReturnStatus SOPC_StaMac_SetSubscriptionNbTokens(SOPC_StaMac_Machine* pSM, uint32_t nbTokens);

/**
 * \brief Delete subscription associated to the given state machine
 */
SOPC_ReturnStatus SOPC_StaMac_DeleteSubscription(SOPC_StaMac_Machine* pSM, uint32_t subscriptionId);

/**
 * \brief Context structure to be provided when using ::SOPC_StaMac_NewCreateMonitoredItems
 */
typedef struct SOPC_CreateMonitoredItems_Ctx
{
    OpcUa_CreateMonitoredItemsResponse* Results; /* It shall be allocated if response expected
                                                    or might be NULL if not necessary for application. */
    uintptr_t outCtxId; /* Contains unique identifier filled by ::SOPC_StaMac_NewCreateMonitoredItems*/
    OpcUa_CreateMonitoredItemsRequest*
        req; /* Contains the request sent to the server (internal use only, freed during treatment)*/
    SOPC_StatusCode serviceFaultResult; /* Shall be initialized to Good (0): set to the ServiceResult when the
                                           server answered with a ServiceFault (the request is then completed) */
} SOPC_CreateMonitoredItems_Ctx;

/**
 * \brief Type of callback called on Subscription Notification
 *
 * \param subscriptionAppCtx    The user application context provided in ::SOPC_StaMac_NewCreateSubscription call
 * \param status                OPC UA status code, \p notification is only valid when ::SOPC_IsGoodStatus
 * \param notificationType      Type of notification received (::OpcUa_DataChangeNotification_EncodeableType,
 *                              ::OpcUa_EventNotificationList_EncodeableType or
 *                              ::OpcUa_StatusChangeNotification_EncodeableType)
 * \param nbNotifElts           Number of elements in \p notification received and in \p monitoredItemCtxArray
 *                              or 0 in case of subscription status change.
 * \param notification          Notification of the type indicated by \p notificationType,
 *                              either pointer to a ::OpcUa_DataChangeNotification,
 *                              ::OpcUa_EventNotificationList or ::OpcUa_StatusChangeNotification.
 *                              Content is freed after callback return, thus any content to record shall be copied.
 * \param monitoredItemCtxArray Array of context for monitored items for which notification were received in
 *                              \p notification.
 *                              Notification element and monitored item context have the same index in the array.
 *
 */
typedef void SOPC_StaMacNotification_Fct(uintptr_t subscriptionAppCtx,
                                         SOPC_StatusCode status,
                                         SOPC_EncodeableType* notificationType,
                                         uint32_t nbNotifElts,
                                         const void* notification,
                                         uintptr_t* monitoredItemCtxArray);
/*
 * \brief Changes the callback for data change notifications on subscription
 *
 * \param pSM             The state machine with a subscription used to create monitored items
 * \param pNotificationCb The callback to be called on data change notifications on created monitored items
 *
 * \return SOPC_STATUS_OK if the callback was successfully set,
 *         otherwise SOPC_STATUS_INVALID_PARAMETER if one of the parameters is NULL or
 *         SOPC_STATUS_INVALID_STATE if a data change notification callback is already set.
 */
SOPC_ReturnStatus SOPC_StaMac_NewConfigureNotificationCallback(SOPC_StaMac_Machine* pSM,
                                                               SOPC_StaMacNotification_Fct* pNotificationCb);

/**
 * \brief Creates new monitored items for the state machine subscription using the request (new API)
 *
 * The \p pAppCtx shall be used to test the effective creation of the MonitoredItem with
 * ::SOPC_StaMac_PopMonItByAppCtx.
 *
 * \param pSM              The state machine with a subscription used to create monitored items
 * \param subscriptionId   The subscriptionId of the subscription related to the monitored items that are to be created
 * \param req              The create monitored items request
 * \param userAppCtxArray  An array of user context defined with the same indexes as the monitored items in \p req.
 *                         The context will be provided in the callback defined by
 *                         when a notification occurs on a monitored item.
 * \param[out] pAppCtx     The create monitored item application context is stored in the pointed structure and
 *                         could be used to call ::SOPC_StaMac_PopMonItByAppCtx
 */
SOPC_ReturnStatus SOPC_StaMac_NewCreateMonitoredItems(SOPC_StaMac_Machine* pSM,
                                                      uint32_t subscriptionId,
                                                      OpcUa_CreateMonitoredItemsRequest* req,
                                                      const uintptr_t* userAppCtxArray,
                                                      SOPC_CreateMonitoredItems_Ctx* pAppCtx);

/**
 * \brief Context structure to be provided when using ::SOPC_StaMac_NewDeleteMonitoredItems
 */
typedef struct SOPC_DeleteMonitoredItems_Ctx
{
    OpcUa_DeleteMonitoredItemsResponse* Results; /* It shall be allocated if response expected
                                                    or might be NULL if not necessary for application. */
    uintptr_t outCtxId; /* Contains unique identifier filled by ::SOPC_StaMac_NewDeleteMonitoredItems */
    OpcUa_DeleteMonitoredItemsRequest*
        req; /* Contains the request sent to the server (internal use only, freed during treatment)*/
    SOPC_StatusCode serviceFaultResult; /* Shall be initialized to Good (0): set to the ServiceResult when the
                                           server answered with a ServiceFault (the request is then completed) */
} SOPC_DeleteMonitoredItems_Ctx;

/**
 * \brief Deletes created monitored items for the state machine subscription using the request (new API)
 *
 * The \p outAppCtx shall be used to test the effective deletion of the MonitoredItem with
 * ::SOPC_StaMac_PopDeleteMonItByAppCtx.
 *
 * \param pSM              The state machine with a subscription for which monitored items shall be deleted
 * \param subscriptionId   The subscriptionId of the subscription related to the monitored items that are to be deleted
 * \param req              The delete monitored items request
 * \param[out] outAppCtx   The delete monitored item application context is stored in the pointed structure and
 *                         could be used to call ::SOPC_StaMac_PopDeleteMonItByAppCtx
 */
SOPC_ReturnStatus SOPC_StaMac_NewDeleteMonitoredItems(SOPC_StaMac_Machine* pSM,
                                                      uint32_t subscriptionId,
                                                      OpcUa_DeleteMonitoredItemsRequest* req,
                                                      SOPC_DeleteMonitoredItems_Ctx* outAppCtx);

/**
 * \brief Returns a bool whether the machine is configured and ready for a new SecureChannel.
 *
 * Note: for now, it is the stInit state.
 */
bool SOPC_StaMac_IsConnectable(SOPC_StaMac_Machine* pSM);

/**
 * \brief Returns a bool whether the machine is in a connected state or not.
 *
 * Connected states are: stActivating, stActivated, stCreating*, stClosingSession.
 */
bool SOPC_StaMac_IsConnected(SOPC_StaMac_Machine* pSM);

/**
 * \brief Returns a bool whether the machine is in stError or not.
 */
bool SOPC_StaMac_IsError(SOPC_StaMac_Machine* pSM);

// Returns true if a subscription creation is in progress
bool SOPC_StaMac_IsSubscriptionInProgress(SOPC_StaMac_Machine* pSM);

// Returns true if the subscription has been successfully created
bool SOPC_StaMac_IsSubscriptionInProgressCreated(SOPC_StaMac_Machine* pSM);

/**
 * \brief Returns the ServiceResult of the ServiceFault that answered the last (Create|Delete)Subscription request,
 *        a Good status if there was no ServiceFault.
 */
SOPC_StatusCode SOPC_StaMac_GetSubscriptionServiceFault(SOPC_StaMac_Machine* pSM);

// Get Subscriptionid of the last created subscription
uint32_t SOPC_StaMac_GetLatestSubscriptionId(SOPC_StaMac_Machine* pSM);

/**
 * \brief Returns true if the machine has an active subscription with id subscriptionId, false otherwise.
 */
bool SOPC_StaMac_HasSubscriptionId(SOPC_StaMac_Machine* pSM, uint32_t subscriptionId);

/**
 * \brief Returns true if the machine has an active subscription with id subscriptionId
 *        and the context provided in ::SOPC_StaMac_NewCreateSubscription, false otherwise.
 *        The server can reuse the id of a subscription it closed, so the context identifies the subscription.
 */
bool SOPC_StaMac_HasSubscription(SOPC_StaMac_Machine* pSM, uint32_t subscriptionId, uintptr_t subscriptionAppCtx);

/**
 * \brief Returns true if the machine has at least one active subscription, false otherwise.
 */
bool SOPC_StaMac_HasAnySubscription(SOPC_StaMac_Machine* pSM);

/**
 * \brief Returns whether the machine has created the MonitoredItems with the given \p appCtx or not.
 *        When it returns true, it is considered acknowledged and the application context is removed from state machine.
 */
bool SOPC_StaMac_PopMonItByAppCtx(SOPC_StaMac_Machine* pSM, SOPC_CreateMonitoredItems_Ctx* pAppCtx);

/**
 * \brief Returns whether the machine has deleted the MonitoredItems with the given \p appCtx or not.
 *        When it returns true, it is considered acknowledged and the application context is removed from state machine.
 */
bool SOPC_StaMac_PopDeleteMonItByAppCtx(SOPC_StaMac_Machine* pSM, SOPC_DeleteMonitoredItems_Ctx* pAppCtx);

/**
 * \brief Returns the user context provided to SOPC_StaMac_Create or modified through SOPC_StaMac_SetUserContext
 */
uintptr_t SOPC_StaMac_GetUserContext(SOPC_StaMac_Machine* pSM);

/**
 * \brief Overwrite the user content in the given state machine
 */
void SOPC_StaMac_SetUserContext(SOPC_StaMac_Machine* pSM, uintptr_t userContext);

/**
 * \brief Handles the events from the Toolkit and changes the state machine state.
 *
 * This function can be called even if the message is not destined to this particular machine.
 * If the event is a response from a request issued with the SOPC_REQUEST_SCOPE_APPLICATION,
 * the generic event callback of the machine is called.
 *
 * \param pSM       The state machine for which event should be handled
 * \param pAppCtx   A pointer to an uintptr_t which will contain the appCtx given to
 *                  SOPC_StaMac_SendRequest(). NULL is valid. 0 indicates "appID unavailable".
 * \param event     The event to be handled in the state machine
 * \param arg       The first parameter (id or status) associated with the event
 * \param pParam    The second parameter associated with the event
 * \param appCtx    The appCtx given by the Toolkit.
 *
 * \warning This function shall be called upon each event raised by the Toolkit.
 *
 * \return True if the event is targeted to the machine (including all request scopes).
 *         False otherwise, or when pSM is NULL.
 */
bool SOPC_StaMac_EventDispatcher(SOPC_StaMac_Machine* pSM,
                                 uintptr_t* pAppCtx,
                                 SOPC_App_Com_Event event,
                                 uint32_t arg,
                                 void* pParam,
                                 uintptr_t appCtx);

#endif /* STATE_MACHINE_H_ */
