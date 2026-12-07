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
 * \brief Validation test of the RegisterServer2 caller checks of the S2OPC Discovery Server.
 *
 * Runs against toolkit_test_discovery_server (opc.tcp://localhost:4841) and checks that:
 * - registration, update and removal are refused on a SecurityPolicy None channel (Bad_SecurityModeInsufficient);
 * - on a secured channel, only the ServerUri matching the client certificate ApplicationUri can be registered,
 *   updated or removed (Bad_ServerUriInvalid otherwise);
 * - refused requests do not change the records returned by FindServersOnNetwork.
 */

#include <check.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "libs2opc_client.h"
#include "libs2opc_client_config_custom.h"
#include "libs2opc_common_config.h"
#include "opcua_statuscodes.h"
#include "sopc_encodeabletype.h"
#include "sopc_mem_alloc.h"
#include "sopc_pki_stack.h"

#include "common_static_security_data.h"

#define DISCOVERY_ENDPOINT_URL "opc.tcp://localhost:4841"
/* ApplicationUri of the client certificate client_2k_cert */
#define OWN_SERVER_URI "urn:S2OPC:localhost"
#define FOREIGN_SERVER_URI "urn:victim:legit-plc-01"
#define LEGIT_URL "opc.tcp://127.0.0.1:4842"
#define ATTACKER_URL "opc.tcp://attacker.evil.example:4841"

static SOPC_SecureConnection_Config* noneConfig = NULL;
static SOPC_SecureConnection_Config* secuConfig = NULL;

static void setup(void)
{
    SOPC_Log_Configuration logConfiguration = SOPC_Common_GetDefaultLogConfiguration();
    logConfiguration.logSysConfig.fileSystemLogConfig.logDirPath = "./toolkit_test_discovery_register_server2_logs/";
    logConfiguration.logLevel = SOPC_LOG_LEVEL_DEBUG;
    SOPC_ReturnStatus status = SOPC_CommonHelper_Initialize(&logConfiguration, NULL);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    status = SOPC_ClientConfigHelper_Initialize();
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    status = SOPC_ClientConfigHelper_SetKeyCertPairFromBytes(sizeof(client_2k_cert), client_2k_cert,
                                                             sizeof(client_2k_key), client_2k_key);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    SOPC_CertificateList* caCert = NULL;
    SOPC_CRLList* caCrl = NULL;
    SOPC_PKIProvider* pkiProvider = NULL;
    status = SOPC_KeyManager_Certificate_CreateOrAddFromDER(cacert, sizeof(cacert), &caCert);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    status = SOPC_KeyManager_CRL_CreateOrAddFromDER(cacrl, sizeof(cacrl), &caCrl);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    status = SOPC_PKIProvider_CreateFromList(caCert, caCrl, NULL, NULL, &pkiProvider);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    SOPC_KeyManager_Certificate_Free(caCert);
    SOPC_KeyManager_CRL_Free(caCrl);
    status = SOPC_ClientConfigHelper_SetPKIprovider(pkiProvider);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    noneConfig = SOPC_ClientConfigHelper_CreateSecureConnection(
        "discovery_none", DISCOVERY_ENDPOINT_URL, OpcUa_MessageSecurityMode_None, SOPC_SecurityPolicy_None);
    ck_assert_ptr_nonnull(noneConfig);

    secuConfig = SOPC_ClientConfigHelper_CreateSecureConnection("discovery_secu", DISCOVERY_ENDPOINT_URL,
                                                                OpcUa_MessageSecurityMode_SignAndEncrypt,
                                                                SOPC_SecurityPolicy_Basic256Sha256);
    ck_assert_ptr_nonnull(secuConfig);
    status =
        SOPC_SecureConnectionConfig_SetServerCertificateFromBytes(secuConfig, sizeof(server_2k_cert), server_2k_cert);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
}

static void teardown(void)
{
    noneConfig = NULL;
    secuConfig = NULL;
    SOPC_ClientConfigHelper_Clear();
    SOPC_CommonHelper_Clear();
}

/* Sends a RegisterServer2 request and returns the service result (ServiceFault result included) */
static SOPC_StatusCode register_server2_with_uri_length(SOPC_SecureConnection_Config* config,
                                                        const char* serverUri,
                                                        size_t serverUriLength,
                                                        const char* discoveryUrl,
                                                        bool isOnline)
{
    OpcUa_RegisterServer2Request* pReq = NULL;
    SOPC_ReturnStatus status =
        SOPC_EncodeableObject_Create(&OpcUa_RegisterServer2Request_EncodeableType, (void**) &pReq);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    OpcUa_RegisteredServer* pServ = &pReq->Server;
    pServ->ServerNames = SOPC_Calloc(1, sizeof(*pServ->ServerNames));
    pServ->DiscoveryUrls = SOPC_Calloc(1, sizeof(*pServ->DiscoveryUrls));
    pReq->DiscoveryConfiguration = SOPC_Calloc(1, sizeof(*pReq->DiscoveryConfiguration));
    ck_assert_ptr_nonnull(pServ->ServerNames);
    ck_assert_ptr_nonnull(pServ->DiscoveryUrls);
    ck_assert_ptr_nonnull(pReq->DiscoveryConfiguration);
    pServ->NoOfServerNames = 1;
    SOPC_LocalizedText_Initialize(pServ->ServerNames);
    pServ->NoOfDiscoveryUrls = 1;
    SOPC_String_Initialize(pServ->DiscoveryUrls);
    pReq->NoOfDiscoveryConfiguration = 1;
    SOPC_ExtensionObject_Initialize(pReq->DiscoveryConfiguration);

    ck_assert(serverUriLength <= INT32_MAX);
    pServ->ServerUri.Data = SOPC_Calloc(serverUriLength + 1, sizeof(*pServ->ServerUri.Data));
    ck_assert_ptr_nonnull(pServ->ServerUri.Data);
    memcpy(pServ->ServerUri.Data, serverUri, serverUriLength);
    pServ->ServerUri.Length = (int32_t) serverUriLength;

    OpcUa_MdnsDiscoveryConfiguration* pMdnsConfig = NULL;
    bool filled =
        SOPC_STATUS_OK == SOPC_String_InitializeFromCString(&pServ->ProductUri, "urn:S2OPC:test:product") &&
        SOPC_STATUS_OK == SOPC_String_InitializeFromCString(&pServ->ServerNames->defaultText, "Registered server") &&
        SOPC_STATUS_OK == SOPC_String_InitializeFromCString(pServ->DiscoveryUrls, discoveryUrl) &&
        SOPC_STATUS_OK == SOPC_ExtensionObject_CreateObject(pReq->DiscoveryConfiguration,
                                                            &OpcUa_MdnsDiscoveryConfiguration_EncodeableType,
                                                            (void**) &pMdnsConfig) &&
        SOPC_STATUS_OK == SOPC_String_InitializeFromCString(&pMdnsConfig->MdnsServerName, "Registered mDNS server");
    ck_assert(filled);
    pServ->ServerType = OpcUa_ApplicationType_Server;
    pServ->IsOnline = isOnline;

    void* pResp = NULL;
    status = SOPC_ClientHelper_DiscoveryServiceSync(config, pReq, &pResp);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    ck_assert_ptr_nonnull(pResp);

    // ServiceFault and RegisterServer2Response both start with the response header
    SOPC_StatusCode result = ((OpcUa_ServiceFault*) pResp)->ResponseHeader.ServiceResult;
    SOPC_EncodeableObject_Delete(*(SOPC_EncodeableType**) pResp, &pResp);
    return result;
}

static SOPC_StatusCode register_server2(SOPC_SecureConnection_Config* config,
                                        const char* serverUri,
                                        const char* discoveryUrl,
                                        bool isOnline)
{
    return register_server2_with_uri_length(config, serverUri, strlen(serverUri), discoveryUrl, isOnline);
}

/* Returns the number of records returned by FindServersOnNetwork (on a None channel) having discoveryUrl */
static int32_t count_servers_on_network(const char* discoveryUrl)
{
    OpcUa_FindServersOnNetworkRequest* pReq = NULL;
    SOPC_ReturnStatus status =
        SOPC_EncodeableObject_Create(&OpcUa_FindServersOnNetworkRequest_EncodeableType, (void**) &pReq);
    ck_assert_int_eq(SOPC_STATUS_OK, status);

    OpcUa_FindServersOnNetworkResponse* pResp = NULL;
    status = SOPC_ClientHelper_DiscoveryServiceSync(noneConfig, pReq, (void**) &pResp);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    ck_assert_ptr_nonnull(pResp);
    ck_assert_ptr_eq(&OpcUa_FindServersOnNetworkResponse_EncodeableType, pResp->encodeableType);

    int32_t count = 0;
    for (int32_t i = 0; i < pResp->NoOfServers; i++)
    {
        if (0 == strcmp(discoveryUrl, SOPC_String_GetRawCString(&pResp->Servers[i].DiscoveryUrl)))
        {
            count++;
        }
    }
    SOPC_EncodeableObject_Delete(pResp->encodeableType, (void**) &pResp);
    return count;
}

START_TEST(test_register_server2_refused_on_none_channel)
{
    ck_assert_uint_eq(OpcUa_BadSecurityModeInsufficient, register_server2(noneConfig, OWN_SERVER_URI, LEGIT_URL, true));
    ck_assert_uint_eq(OpcUa_BadSecurityModeInsufficient,
                      register_server2(noneConfig, FOREIGN_SERVER_URI, ATTACKER_URL, true));
    ck_assert_int_eq(0, count_servers_on_network(LEGIT_URL));
    ck_assert_int_eq(0, count_servers_on_network(ATTACKER_URL));
}
END_TEST

START_TEST(test_register_server2_ownership)
{
    // Owner registers its record on a secured channel
    ck_assert_uint_eq(SOPC_GoodGenericStatus, register_server2(secuConfig, OWN_SERVER_URI, LEGIT_URL, true));
    ck_assert_int_eq(1, count_servers_on_network(LEGIT_URL));

    // Record can be neither overwritten nor removed on a None channel
    ck_assert_uint_eq(OpcUa_BadSecurityModeInsufficient,
                      register_server2(noneConfig, OWN_SERVER_URI, ATTACKER_URL, true));
    ck_assert_uint_eq(OpcUa_BadSecurityModeInsufficient,
                      register_server2(noneConfig, OWN_SERVER_URI, LEGIT_URL, false));

    // A trusted client cannot register a ServerUri that does not match its certificate
    ck_assert_uint_eq(OpcUa_BadServerUriInvalid, register_server2(secuConfig, FOREIGN_SERVER_URI, ATTACKER_URL, true));
    ck_assert_uint_eq(OpcUa_BadServerUriInvalid, register_server2(secuConfig, FOREIGN_SERVER_URI, LEGIT_URL, false));
    ck_assert_int_eq(1, count_servers_on_network(LEGIT_URL));
    ck_assert_int_eq(0, count_servers_on_network(ATTACKER_URL));

    // A ServerUri containing an embedded NUL must not be accepted as the certificate URI.
    const char invalidServerUri[] = OWN_SERVER_URI "\0suffix";
    ck_assert_uint_eq(OpcUa_BadServerUriInvalid,
                      register_server2_with_uri_length(secuConfig, invalidServerUri, sizeof(invalidServerUri) - 1,
                                                       ATTACKER_URL, true));
    ck_assert_int_eq(1, count_servers_on_network(LEGIT_URL));
    ck_assert_int_eq(0, count_servers_on_network(ATTACKER_URL));

    // Owner removes its record
    ck_assert_uint_eq(SOPC_GoodGenericStatus, register_server2(secuConfig, OWN_SERVER_URI, LEGIT_URL, false));
    ck_assert_int_eq(0, count_servers_on_network(LEGIT_URL));
}
END_TEST

static Suite* discovery_register_server2_suite(void)
{
    Suite* s = suite_create("Discovery server RegisterServer2 caller checks");
    TCase* tc = tcase_create("RegisterServer2");
    tcase_add_checked_fixture(tc, setup, teardown);
    tcase_add_test(tc, test_register_server2_refused_on_none_channel);
    tcase_add_test(tc, test_register_server2_ownership);
    suite_add_tcase(s, tc);
    return s;
}

int main(void)
{
    SRunner* sr = srunner_create(discovery_register_server2_suite());
    // Single process: the toolkit is initialized and cleared by each test fixture
    srunner_set_fork_status(sr, CK_NOFORK);
    srunner_run_all(sr, CK_NORMAL);
    int number_failed = srunner_ntests_failed(sr);
    srunner_free(sr);
    return (number_failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
