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
 * \brief Contains the configuration constants used by the Tookit. Those constants could be modified for specific use.
 *
 */

#ifndef SOPC_TOOLKIT_CONFIG_CONSTANTS_H_
#define SOPC_TOOLKIT_CONFIG_CONSTANTS_H_

#include <stdbool.h>

#include "sopc_common_constants.h"

/* See sopc_common_constants.h for common part constants */

/** @brief Maximum number of operations in a request accepted by server (Read, Write, etc.) */
#ifndef SOPC_MAX_OPERATIONS_PER_MSG
#define SOPC_MAX_OPERATIONS_PER_MSG 5000
#endif /* SOPC_MAX_OPERATIONS_PER_MSG */

/** @brief Maximum number of heavy operations in a request accepted by server (AddNodes) */
#ifndef SOPC_MAX_HEAVY_OPERATIONS_PER_MSG
#define SOPC_MAX_HEAVY_OPERATIONS_PER_MSG 1000
#endif /* SOPC_MAX_OPERATIONS_PER_MSG */

/* TCP SOCKETS CONFIGURATION */

/** @brief Maximum number of TCP sockets (listeners and connections) */
#ifndef SOPC_MAX_SOCKETS
#define SOPC_MAX_SOCKETS 150
#endif /* SOPC_MAX_SOCKETS */

/** @brief Maximum number of TCP sockets connections on a socket listener */
#ifndef SOPC_MAX_SOCKETS_CONNECTIONS
#define SOPC_MAX_SOCKETS_CONNECTIONS 50
#endif /* SOPC_MAX_SOCKETS_CONNECTIONS */

/** @brief Minimum byte buffer size allocated to read data from socket and send it to chunk manager */
#ifndef SOPC_MIN_BYTE_BUFFER_SIZE_READ_SOCKET
#define SOPC_MIN_BYTE_BUFFER_SIZE_READ_SOCKET 1024
#endif /* SOPC_MIN_BYTE_BUFFER_SIZE_READ_SOCKET */

/* SECURE CHANNEL CONFIGURATION */

/** @brief Maximum number of classic endpoint descriptions configured (same as number of connection listeners).
 *         This is also the maximum number of reverse endpoint descriptions configured (in addition to classic ones).
 */
#ifndef SOPC_MAX_ENDPOINT_DESCRIPTION_CONFIGURATIONS
#define SOPC_MAX_ENDPOINT_DESCRIPTION_CONFIGURATIONS 10
#endif /* SOPC_MAX_ENDPOINT_DESCRIPTION_CONFIGURATIONS */

#ifndef SOPC_LISTENER_LISTEN_ALL_INTERFACES
#define SOPC_LISTENER_LISTEN_ALL_INTERFACES true
#endif /* SOPC_LISTENER_LISTEN_ALL_INTERFACES */

/** @brief Maximum number of secure channel connections (and configurations) established */
#ifndef SOPC_MAX_SECURE_CONNECTIONS
#define SOPC_MAX_SECURE_CONNECTIONS 21
#endif /* SOPC_MAX_SECURE_CONNECTIONS */

/** @brief SOPC_MAX_SECURE_CONNECTIONS defines the simultaneous stable SC,
 *         More slots are used (+25%) to check if old connection can be closed when maximum is reached.
 *         If an old connection is closed for each of the buffered new connection attempt,
 *         those are kept otherwise buffered new connection are closed
 */
#define SOPC_MAX_SECURE_CONNECTIONS_PLUS_BUFFERED (5 * SOPC_MAX_SECURE_CONNECTIONS / 4)

/** @brief Minimum value for OPN requestedLifetime parameter */
#ifndef SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME
#define SOPC_MINIMUM_SECURE_CONNECTION_LIFETIME 1000
#endif

/** @brief Maximum number of requests sent by client pending */
#ifndef SOPC_MAX_PENDING_REQUESTS
#define SOPC_MAX_PENDING_REQUESTS 128
#endif

/** @brief Maximum time before a response shall be received after sending a request (0 means no limit).
 *  Note: the request timeoutHint parameter is set to SOPC_REQUEST_TIMEOUT_MS/2 to let a margin regarding timeoutHint:
 *  a server evaluating the TimeoutHint answers with a Bad_Timeout ServiceFault before the client timeout elapses,
 *  which is reported as a request failure without closing the connection (whereas the client timeout does).
 */
#ifndef SOPC_REQUEST_TIMEOUT_MS
#define SOPC_REQUEST_TIMEOUT_MS 10000
#endif

/** @brief Server side: when true, a service request on session (e.g. Read, Write, Browse, Publish) is not decoded nor
 *  treated if its RequestHeader TimeoutHint (non-zero) already elapsed since its reception by the services layer:
 *  a ServiceFault with Bad_Timeout is returned instead (OPC UA Part 4 RequestHeader TimeoutHint).
 *  It avoids treating requests for which the client does not expect a response anymore (e.g. in case of overload).
 *  Note: session treatment requests (CreateSession, ActivateSession, CloseSession) are never checked.
 */
#ifndef SOPC_SERVER_CHECK_REQUEST_TIMEOUT_HINT
#define SOPC_SERVER_CHECK_REQUEST_TIMEOUT_HINT true
#endif

/** @brief Server side: margin in milliseconds subtracted from the request TimeoutHint when checking it
 *  (see ::SOPC_SERVER_CHECK_REQUEST_TIMEOUT_HINT): a request is considered expired when
 *  (elapsed time since reception + margin) > TimeoutHint.
 *  Default is 0: OPC UA Part 4 states that the server should wait at minimum the TimeoutHint after it received
 *  the request before cancelling it. A non-zero margin anticipates the expiration to take into account the time
 *  needed to send the response to the client.
 */
#ifndef SOPC_SERVER_REQUEST_TIMEOUT_HINT_MARGIN_MS
#define SOPC_SERVER_REQUEST_TIMEOUT_HINT_MARGIN_MS 0
#endif

/** @brief Elapsed time after which SC connection establishment is considered timeout
 * (elapsed time between socket connection and OPN response message)
 *
 * \note For a server reverse connection, the wait for the Hello message after the ReverseHello was sent
 *       is bounded by ::SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS instead.
 *       This timeout applies again from the Hello reception to the OPN response.
 *
 * \note For a client reverse connection, this timeout first bounds the wait for the ReverseHello
 *       from the reverse connection request, then it applies again from the ReverseHello reception
 *       to the OPN response: the whole establishment can last up to twice this value.
 *       A channel close requested during the establishment completes on the timeout expiry.
 * */
#ifndef SOPC_SC_CONNECTION_TIMEOUT_MS
#define SOPC_SC_CONNECTION_TIMEOUT_MS 10000
#endif

/** @brief Maximum number of configured reverse connection from a server endpoint to clients */
#ifndef SOPC_MAX_REVERSE_CLIENT_CONNECTIONS
#define SOPC_MAX_REVERSE_CLIENT_CONNECTIONS 5
#endif

/** @brief Delay before retrying to establish a reverse connection when socket connection failed */
#ifndef SOPC_REVERSE_CONNECTION_RETRY_DELAY_MS
#define SOPC_REVERSE_CONNECTION_RETRY_DELAY_MS 1000
#endif

/** @brief Delay for reception of reverse hello message after server socket connection */
#ifndef SOPC_REVERSE_CONNECTION_RECEIVE_RHE_DELAY_MS
#define SOPC_REVERSE_CONNECTION_RECEIVE_RHE_DELAY_MS 1000
#endif

/** @brief Server reverse connection: maximum time to wait for the Hello message after the ReverseHello was sent.
 *
 * OPC UA Part 6 (7.1.3) allows the client to keep the socket open and pause after the ReverseHello.
 * On expiry, the server sends an ERR message (Bad_Timeout), closes the socket and opens a new reverse connection.
 *
 * \note 0 means no limit. It is not recommended because a vanished client would keep the reverse connection
 *       half-open.
 */
#ifndef SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS
#define SOPC_REVERSE_CONNECTION_WAIT_HELLO_TIMEOUT_MS 3600000
#endif

/* SESSION CONFIGURATION */

/** @brief Maximum number of sessions established */
#ifndef SOPC_MAX_SESSIONS
#define SOPC_MAX_SESSIONS 20
#endif /* SOPC_MAX_SESSIONS */

/** @brief Maximum number of sessions per secure channel connection */
#ifndef SOPC_MAX_SESSIONS_PER_SECURE_CONNECTION
#define SOPC_MAX_SESSIONS_PER_SECURE_CONNECTION 5
#endif

/** @brief Client requested timeout for which a session shall remain open without activity */
#ifndef SOPC_REQUESTED_SESSION_TIMEOUT
#define SOPC_REQUESTED_SESSION_TIMEOUT 60000 /* 60 seconds */
#endif

/** @brief Minimum session timeout accepted by server */
#ifndef SOPC_MIN_SESSION_TIMEOUT
#define SOPC_MIN_SESSION_TIMEOUT 10000 /* 10 seconds */
#endif

/** @brief Maximum session timeout accepted by server */
#ifndef SOPC_MAX_SESSION_TIMEOUT
#define SOPC_MAX_SESSION_TIMEOUT 600000 /* 10 minutes */
#endif

/** @brief Maximum number of subscriptions per session */
#ifndef SOPC_MAX_SESSION_SUBSCRIPTIONS
#define SOPC_MAX_SESSION_SUBSCRIPTIONS 10
#endif

/** @brief Maximum number of session user authentication failure attempts
 *         before the session is closed.
 */
#ifndef SOPC_MAX_SESSION_AUTH_ATTEMPTS
#define SOPC_MAX_SESSION_AUTH_ATTEMPTS 3
#endif

/** @brief Period of time in seconds during which new sessions creation will be blocked on the secure channel
 *         when ::SOPC_MAX_SESSION_AUTH_ATTEMPTS user authentication failure attempts occurred.
 */
#ifndef SOPC_CREATE_SESSION_LOCK_DELAY_SECS
#define SOPC_CREATE_SESSION_LOCK_DELAY_SECS 60
#endif

/** @brief Minimum delay in seconds to activate a created session.
 *         After this delay the session might be closed by server
 *         if maximum number of session used is almost reached.
 */
#ifndef SOPC_SESSION_ACTIVATION_MIN_DELAY_SECS
#define SOPC_SESSION_ACTIVATION_MIN_DELAY_SECS 10
#endif

/* SUBSCRIPTION CONFIGURATION */

/** @brief Maximum total number of subscriptions */
#ifndef SOPC_MAX_SUBSCRIPTIONS
#define SOPC_MAX_SUBSCRIPTIONS SOPC_MAX_SESSIONS
#endif

/**
 * @brief Maximum publish requests stored by server for a session.
 *        Default value is 3 times the maximum number of subscriptions.
 */
#ifndef SOPC_MAX_SESSION_PUBLISH_REQUESTS
#define SOPC_MAX_SESSION_PUBLISH_REQUESTS 3 * SOPC_MAX_SESSION_SUBSCRIPTIONS
#endif

#if SOPC_MAX_SESSION_PUBLISH_REQUESTS < SOPC_MAX_SESSION_SUBSCRIPTIONS
#error "SOPC_MAX_SESSION_PUBLISH_REQUESTS must be >= SOPC_MAX_SESSION_SUBSCRIPTIONS"
#endif

/**
 * @deprecated Use SOPC_MAX_SESSION_PUBLISH_REQUESTS instead
 */
#ifndef SOPC_MAX_SUBSCRIPTION_PUBLISH_REQUESTS
#define SOPC_MAX_SUBSCRIPTION_PUBLISH_REQUESTS SOPC_MAX_SESSION_PUBLISH_REQUESTS
#endif

/** @brief Maximum number of notification messages stored for republish service in a subscription.
 *         Default value is 2 times the number of publish requests stored per session.
 */
#ifndef SOPC_MAX_SUBSCRIPTION_REPUBLISH_MESSAGES
#define SOPC_MAX_SUBSCRIPTION_REPUBLISH_MESSAGES (2 * SOPC_MAX_SESSION_PUBLISH_REQUESTS)
#endif

/** @brief Minimum publish interval of a subscription in milliseconds.
 *         Shall be a multiple of ::SOPC_TIMER_RESOLUTION_MS: the requested publish interval is revised within
 *         [::SOPC_MIN_SUBSCRIPTION_INTERVAL_DURATION, ::SOPC_MAX_SUBSCRIPTION_INTERVAL_DURATION] to the nearest
 *         multiple of ::SOPC_TIMER_RESOLUTION_MS (upper one on tie).
 */
#ifndef SOPC_MIN_SUBSCRIPTION_INTERVAL_DURATION
#define SOPC_MIN_SUBSCRIPTION_INTERVAL_DURATION 100 /* 100 ms */
#endif

/** @brief Maximum publish interval of a subscription in milliseconds.
 *         Shall be a multiple of ::SOPC_TIMER_RESOLUTION_MS (see ::SOPC_MIN_SUBSCRIPTION_INTERVAL_DURATION).
 */
#ifndef SOPC_MAX_SUBSCRIPTION_INTERVAL_DURATION
#define SOPC_MAX_SUBSCRIPTION_INTERVAL_DURATION 3600000 /* 1 hour */
#endif

/** @brief Minimum number of publish intervals before a keep alive is sent (server to client) */
#ifndef SOPC_MIN_KEEPALIVE_PUBLISH_INTERVALS
#define SOPC_MIN_KEEPALIVE_PUBLISH_INTERVALS 1
#endif

/** @brief Maximum number of publish intervals before a keep alive is sent (server to client) */
#ifndef SOPC_MAX_KEEPALIVE_PUBLISH_INTERVALS
#define SOPC_MAX_KEEPALIVE_PUBLISH_INTERVALS 100
#endif

/** @brief Minimum number of publish intervals before lifetime expired (client to server communication) */
#ifndef SOPC_MIN_LIFETIME_PUBLISH_INTERVALS
#define SOPC_MIN_LIFETIME_PUBLISH_INTERVALS 3 /* >= 3 KeepAlive */
#endif

/** @brief Maximum number of publish intervals before lifetime expired (client to server communication) */
#ifndef SOPC_MAX_LIFETIME_PUBLISH_INTERVALS
#define SOPC_MAX_LIFETIME_PUBLISH_INTERVALS 300 /* >= 3 KeepAlive */
#endif

/** @brief Maximum number of MonitoredItems in one subscription.
 *  A MonitoredItem creation beyond this limit fails with OpcUa_BadTooManyMonitoredItems.
 *  0 means no limit.
 */
#ifndef SOPC_MAX_MONITORED_ITEMS_PER_SUBSCRIPTION
#define SOPC_MAX_MONITORED_ITEMS_PER_SUBSCRIPTION 10000
#endif

/** @brief Maximum number of MonitoredItems in the server (all subscriptions of all sessions).
 *  A MonitoredItem creation beyond this limit fails with OpcUa_BadTooManyMonitoredItems.
 *  0 means no limit (only the available memory limits the number of MonitoredItems).
 *  Default value is the maximum number of subscriptions times the maximum number of MonitoredItems per subscription.
 *  Note: memory used by a MonitoredItem depends on its queue size, see ::SOPC_MAX_NOTIFICATION_QUEUE_SIZE
 *  and ::SOPC_MAX_EVENT_NOTIFICATION_QUEUE_SIZE.
 */
#ifndef SOPC_MAX_MONITORED_ITEMS
#define SOPC_MAX_MONITORED_ITEMS (SOPC_MAX_SUBSCRIPTIONS * SOPC_MAX_MONITORED_ITEMS_PER_SUBSCRIPTION)
#endif

/** @brief Maximum size of a MonitoredItem data notification queue */
#ifndef SOPC_MAX_NOTIFICATION_QUEUE_SIZE
#define SOPC_MAX_NOTIFICATION_QUEUE_SIZE 50
#endif

/** @brief Minimum size of a MonitoredItem event notification queue.
 *  Note: size used when a client requests a queue size of 1 (e.g. UACTT for Auditing tests).
 */
#ifndef SOPC_MIN_EVENT_NOTIFICATION_QUEUE_SIZE
#define SOPC_MIN_EVENT_NOTIFICATION_QUEUE_SIZE 50
#endif

/** @brief Default size of a MonitoredItem event notification queue */
#ifndef SOPC_DEFAULT_EVENT_NOTIFICATION_QUEUE_SIZE
#define SOPC_DEFAULT_EVENT_NOTIFICATION_QUEUE_SIZE 100
#endif

/** @brief Maximum size of a MonitoredItem event notification queue */
#ifndef SOPC_MAX_EVENT_NOTIFICATION_QUEUE_SIZE
#define SOPC_MAX_EVENT_NOTIFICATION_QUEUE_SIZE 500
#endif

/** @brief Maximum number of select clauses in a MonitoredItem EventFilter */
#ifndef SOPC_MAX_EVENT_SELECT_CLAUSES
#define SOPC_MAX_EVENT_SELECT_CLAUSES 256
#endif

/** @brief Initial capacity of the MonitoredItem queue of a Subscription (auto-grows, doubling,
 *         as more MonitoredItems are created; this only sizes the first allocation). */
#ifndef SOPC_SUBSCRIPTION_MONITORED_ITEM_QUEUE_INITIAL_SIZE
#define SOPC_SUBSCRIPTION_MONITORED_ITEM_QUEUE_INITIAL_SIZE 16
#endif

/** @brief Initial capacity of the MonitoredItem queue kept for each watched Node (auto-grows, doubling,
 *         if several MonitoredItems watch the same Node). Kept low by default since there can be as
 *         many of these queues as distinct watched Nodes, and most Nodes are watched by a single
 *         MonitoredItem. */
#ifndef SOPC_NODE_MONITORED_ITEM_QUEUE_INITIAL_SIZE
#define SOPC_NODE_MONITORED_ITEM_QUEUE_INITIAL_SIZE 2
#endif

/** @brief Size of the notification elements static memory pool.
 *   Note 1: if the number of simultaneous notification elements is less than this value
 *           no dynamic allocation is done, otherwise it fallback on classic ::SOPC_Malloc.
 *   Note 2: 0 means no static pool: notification elements are always allocated with ::SOPC_Malloc.
 */
#ifndef SOPC_NOTIF_ELTS_STATIC_MEM_POOL_SIZE
#define SOPC_NOTIF_ELTS_STATIC_MEM_POOL_SIZE 5000
#endif

/** @brief Size of the write values static memory pool.
 *         Write values are used for internal data change event on each write operation (2 instances)
 *         and write values instances are present in each data notification element of subscriptions.
 *   Note 1: Since at least 1 write value per data notification element is present,
 *           it shall be greater or equal to SOPC_NOTIF_ELTS_STATIC_MEM_POOL_SIZE unless it is 0
 *           (checked at compile time).
 *           Default value is empirical but manage to treat 2500 simultaneous write operations
 *           and 5000 notifications elts (2 monitored items on the 2500 changes)
 *   Note 2: if the number of simultaneous notification elements is less than this value
 *           no dynamic allocation is done, otherwise it fallback on classic ::SOPC_Malloc.
 *   Note 3: 0 means no static pool: write values are always allocated with ::SOPC_Malloc.
 */
#ifndef SOPC_WRITE_VALUES_POOL_SIZE
#define SOPC_WRITE_VALUES_POOL_SIZE (2 * SOPC_NOTIF_ELTS_STATIC_MEM_POOL_SIZE)
#endif

/* TRANSLATE BROWSE PATH MANAGEMENT */

/** @brief Maximum number of matches to return for a given relative path
 * Note: 3 arrays of this size are allocated in B model.
 */
#ifndef SOPC_MAX_TRANSLATE_BROWSE_PATH_MATCHES
#define SOPC_MAX_TRANSLATE_BROWSE_PATH_MATCHES 10
#endif

/* ALARM & CONDITION MANAGEMENT */

/** @brief Server Alarm & Condition EventIds recorded for an A&C instance state (Ack / Conf / Global)
 *  For Acked or Confirmed state, this is the maximum number of EventIds recorded since the last change to False state.
 *  Another list of EventIds is recorded globally to be able to evaluate Comment() method call.
 */
#ifndef S2OPC_SERVER_ALARM_MAX_EVENT_IDS_RECORDED
#define S2OPC_SERVER_ALARM_MAX_EVENT_IDS_RECORDED 20
#endif

/* ADDRESS SPACE MANAGEMENT */

/** @brief Node management services activation for clients (AddNodes and DeleteNodes)
 * Note: the services are always accessible as server local service if address space is not constant nor statically
 * defined.
 * */
#ifndef S2OPC_NODE_MANAGEMENT
#define S2OPC_NODE_MANAGEMENT false
#endif

/** @brief Activation of HistoryRead service (RawRead only): external treatment to be implemented by application */
#ifndef S2OPC_EXTERNAL_HISTORY_RAW_READ_SERVICE
#define S2OPC_EXTERNAL_HISTORY_RAW_READ_SERVICE false
#endif

/** @brief DeleteNodes option to recursively delete child nodes of the requested deleted node. */
#ifndef S2OPC_NODE_DELETE_CHILD_NODES
#define S2OPC_NODE_DELETE_CHILD_NODES true
#endif

/** @brief DeleteNodes option to consider "Organizes" reference type when regarding for child nodes. */
#ifndef S2OPC_NODE_DELETE_ORGANIZES_CHILD_NODES
#define S2OPC_NODE_DELETE_ORGANIZES_CHILD_NODES true
#endif

/** @brief Selects whether the AddNodes service adds only mandatory child nodes of the added node type (if false) or
 * also optional nodes (if true). */
#ifndef S2OPC_NODE_ADD_OPTIONAL
#define S2OPC_NODE_ADD_OPTIONAL false
#endif

/** @brief Selects whether the AddNodes internal operation adds child nodes (true) or only added node (false) */
#ifndef S2OPC_NODE_INTERNAL_ADD_CHILD_NODES
#define S2OPC_NODE_INTERNAL_ADD_CHILD_NODES true
#endif

/** @brief Selects whether the AddNodes operation adds 'HasTypeDefinition' inverse reference from type node to child
 * node. */
#ifndef S2OPC_NODE_ADD_INVERSE_TYPEDEF
#define S2OPC_NODE_ADD_INVERSE_TYPEDEF true
#endif

/** @brief Selects whether the AddNodes operation needs to verify if the BrowseName of the added node is unique among
 *  its parent's references. */
#ifndef S2OPC_NODE_DISABLE_CHECK_UNIQUENESS_BROWSENAME
#define S2OPC_NODE_DISABLE_CHECK_UNIQUENESS_BROWSENAME false
#endif

/** @brief Event management services activation for servers */
#ifndef S2OPC_EVENT_MANAGEMENT
#define S2OPC_EVENT_MANAGEMENT false
#endif

/* PROFILE MANAGEMENT */

#ifndef S2OPC_NANO_PROFILE
#define S2OPC_NANO_PROFILE false
#endif

/* REGISTERED SERVER MANAGEMENT */
#ifndef SOPC_REGISTERED_SERVER_EXPIRATION_DELAY_SECS
#define SOPC_REGISTERED_SERVER_EXPIRATION_DELAY_SECS 600 /* 600 seconds */
#endif

#include "sopc_config_constants_check.h"

#endif /* SOPC_TOOLKIT_CONFIG_CONSTANTS_H_ */
