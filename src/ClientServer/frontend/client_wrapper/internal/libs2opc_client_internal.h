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
 * \privatesection
 *
 * \brief Internal module used to manage the wrapper for client config. It should not be used outside of the client
 * wrapper implementation.
 *
 */

#ifndef LIBS2OPC_CLIENT_INTERNAL_H_
#define LIBS2OPC_CLIENT_INTERNAL_H_

#include <stdbool.h>

#include "libs2opc_client.h"

#include "sopc_mutexes.h"
#include "sopc_singly_linked_list.h"
#include "sopc_toolkit_config.h"
#include "sopc_user_app_itf.h"

// The client helper dedicated configuration in addition to configuration ::SOPC_S2OPC_Config
typedef struct SOPC_ClientHelper_Config
{
    // Flag atomically set when the structure is initialized during call to SOPC_ClientConfigHelper_Initialize
    // and singleton config is initialized
    int32_t initialized;
    SOPC_Mutex configMutex;
    SOPC_Condition reverseEPsClosedCond;

    SOPC_ClientConnection* secureConnections[SOPC_MAX_CLIENT_SECURE_CONNECTIONS_CONFIG];
    SOPC_ReverseEndpointConfigIdx
        configuredReverseEndpointsToCfgIdx[SOPC_MAX_CLIENT_SECURE_CONNECTIONS_CONFIG]; // Max 1 per secure connection
    bool openedReverseEndpointsFromCfgIdx[SOPC_MAX_ENDPOINT_DESCRIPTION_CONFIGURATIONS +
                                          1]; // index is valid
                                              // (SOPC_ReverseEndpointConfigIdx -
                                              // SOPC_MAX_ENDPOINT_DESCRIPTION_CONFIGURATIONS)
                                              // : ]0 : SOPC_MAX_ENDPOINT_DESCRIPTION_CONFIGURATIONS]

    SOPC_ServiceAsyncResp_Fct* asyncRespCb;

    SOPC_GetPassword_Fct* getClientKeyPasswordCb;

    SOPC_GetClientUserKeyPassword_Fct* getUserKeyPasswordCb;
    SOPC_GetClientUserNamePassword_Fct* getUserNamePasswordCb;

    /* Request contexts (SOPC_StaMac_ReqCtx*) removed from their connection but still referenced by the toolkit.
     * Their late response or failure event is ignored and frees them, otherwise the client clear frees them.
     * Access requires configMutex. */
    SOPC_SLinkedList* orphanReqCtxList;

    /* True during a toolkit event treatment in the Application thread.
     * The treatment can still use a connection cleared meanwhile, so the free of the connection is deferred
     * to the end of the treatment (deferredFreeConnections list, linked through the connections).
     * Access requires configMutex. */
    bool eventTreatmentInProgress;
    SOPC_ClientConnection* deferredFreeConnections;
} SOPC_ClientHelper_Config;

// The singleton configuration structure
extern SOPC_ClientHelper_Config sopc_client_helper_config;

// Returns true if the client is initialize, false otherwise
bool SOPC_ClientInternal_IsInitialized(void);

void SOPC_ClientInternal_ToolkitEventCallback(SOPC_App_Com_Event event,
                                              uint32_t IdOrStatus,
                                              void* param,
                                              uintptr_t appContext);

// Frees the cleared connections whose free was deferred. The caller must hold configMutex.
void SOPC_ClientInternal_FreeDeferredConnections(void);

// Finalize the SecureChannel configuration by parsing the necessary files
SOPC_ReturnStatus SOPC_ClientConfigHelper_Finalize_SecureConnectionConfig(SOPC_Client_Config* cConfig,
                                                                          SOPC_SecureConnection_Config* secConnConfig);

/**
 * \brief Function to call the callback to retrieve password for decryption of the Client private key.
 *
 * \param[out] outPassword   the newly allocated password.
 *
 * \return                   true in case of success, otherwise false.
 *
 */
bool SOPC_ClientInternal_GetClientKeyPassword(char** outPassword);

/**
 * \brief Function to call the callback to retrieve password for decryption of the user private key associated to given
 *        cert Sha1.
 *
 * \param secConnConfig      the secure connection configuration for the session to activate.
 * \param[out] outPassword   the newly allocated password.
 *
 * \return                   true in case of success, otherwise false.
 *
 */
bool SOPC_ClientInternal_GetUserKeyPassword(const SOPC_SecureConnection_Config* secConnConfig,
                                            const char* cert1Sha1,
                                            char** outPassword);

/**
 * \brief Function to call the callback to retrieve the username and password for the session to activate
 *
 * \param secConnConfig      the secure connection configuration for the session to activate
 * \param[out] outUserName   the newly allocated user name.
 * \param[out] outPassword   the newly allocated password.
 *
 * \return                   true in case of success, otherwise false.
 *
 */
bool SOPC_ClientInternal_GetUserNamePassword(const SOPC_SecureConnection_Config* secConnConfig,
                                             char** outUserName,
                                             char** outPassword);

uint32_t SOPC_ClientInternal_GetReverseEPcfgIdxNoOffset(SOPC_ReverseEndpointConfigIdx rEPcfgIdx);

/**
 * \brief Callback instance to be used on client application key / certificate pair update
 */
void SOPC_ClientInternal_KeyCertPairUpdateCb(uintptr_t updateParam);

/**
 * \brief Callback instance to be used on client PKI update
 */
void SOPC_ClientInternal_PKIProviderUpdateCb(uintptr_t updateParam);

#endif /* LIBS2OPC_CLIENT_INTERNAL_H_ */
