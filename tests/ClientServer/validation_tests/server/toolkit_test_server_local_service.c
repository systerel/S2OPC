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
#include <stdio.h>
#include <string.h>

#include "opcua_Custom_identifiers.h"
#include "opcua_identifiers.h"
#include "opcua_statuscodes.h"
#include "sopc_address_space.h"
#include "sopc_assert.h"
#include "sopc_atomic.h"
#include "sopc_common.h"
#include "sopc_encodeabletype.h"
#include "sopc_encoder.h"
#include "sopc_helper_askpass.h"
#include "sopc_helper_statuscodes.h"
#include "sopc_macros.h"
#include "sopc_mem_alloc.h"
#include "sopc_pki_stack.h"
#include "sopc_threads.h"

#include "libs2opc_common_config.h"
#include "libs2opc_request_builder.h"
#include "libs2opc_server.h"
#include "libs2opc_server_config.h"
#include "libs2opc_server_config_custom.h"

#include "embedded/sopc_addspace_loader.h"

#include "test_results.h"
#include "testlib_read_response.h"
#include "testlib_write.h"

#include "custom_types.h"

#define XML_UA_NODESET_PATH "./S2OPC_Test_NodeSet.xml"

#define SOPC_PKI_PATH "./S2OPC_Demo_PKI"

#define DEFAULT_ENDPOINT_URL "opc.tcp://localhost:4841"
#define DEFAULT_APPLICATION_URI "urn:S2OPC:localhost"
#define DEFAULT_PRODUCT_URI "urn:S2OPC:localhost:product"

#define NB_OF_REFERENCES_DIALOG_CONDITION 31
#define NB_OF_CHILD_DIALOG_CONDITION NB_OF_REFERENCES_DIALOG_CONDITION - 2
#define NB_OF_REFERENCE_DIALOG_COND_TYPE_ENABLED_STATE 3

#define CUSTOM_BUILD_INFO_PRODUCT_NAME "S2OPC toolkit test server (custom build info)"

static int32_t nonRegWriteResponses = 0;

static uint32_t cptReadResps = 0;

static const SOPC_NodeId newObjNodeId = SOPC_NODEID_STRING(1, "NewObjNodeId");
static const SOPC_NodeId newMetNodeId = SOPC_NODEID_STRING(1, "NewMetNodeId");
static const SOPC_NodeId OrganizeTypeId = SOPC_NODEID_NS0_NUMERIC(OpcUaId_Organizes);
static const SOPC_NodeId HasComponentTypeId = SOPC_NODEID_NS0_NUMERIC(OpcUaId_HasComponent);
static const SOPC_NodeId HasTypeDefinitionId = SOPC_NODEID_NS0_NUMERIC(OpcUaId_HasTypeDefinition);
static const SOPC_NodeId HasPropertyType = SOPC_NODEID_NS0_NUMERIC(OpcUaId_HasProperty);
static const SOPC_NodeId DialogConditionType = SOPC_NODEID_NS0_NUMERIC(OpcUaId_DialogConditionType);
static const SOPC_NodeId ObjectsFolder = SOPC_NODEID_NS0_NUMERIC(OpcUaId_ObjectsFolder);

static const SOPC_QualifiedName EnabledStateQName = SOPC_QUALIFIED_NAME(0, "EnabledState");

static void SOPC_ServerStoppedCallback(SOPC_ReturnStatus status)
{
    SOPC_UNUSED_ARG(status);
}

static void SOPC_LocalServiceDefaultWriteAddRespCallback(SOPC_EncodeableType* encType,
                                                         void* response,
                                                         uintptr_t appContext)
{
    SOPC_ASSERT(appContext == 1);
    if (encType == &OpcUa_WriteResponse_EncodeableType)
    {
        // Check context value is same as one provided with request
        SOPC_ASSERT(1 == appContext);
        printf("<Test_Server_Local_Service: received local service  WriteResponse \n");
        OpcUa_WriteResponse* writeResp = (OpcUa_WriteResponse*) response;
        test_results_set_service_result(tlibw_verify_response(test_results_get_WriteRequest(), writeResp));
    }
    else if (encType == &OpcUa_AddNodesResponse_EncodeableType)
    {
        // Check context value is same as one provided with request
        SOPC_ASSERT(1 == appContext);
        printf("<Test_Server_Local_Service: received local service AddNodeResponse \n");
        OpcUa_AddNodesResponse* addNodeResp = (OpcUa_AddNodesResponse*) response;
        // Check that a node with good NodeId has been added
        if (2 == addNodeResp->NoOfResults)
        {
            char* nodeIdAddedStr1 = SOPC_NodeId_ToCString(&addNodeResp->Results[0].AddedNodeId);
            char* nodeIdAddedStr2 = SOPC_NodeId_ToCString(&addNodeResp->Results[1].AddedNodeId);
            printf("NodeId of added nodes: '%s', '%s'\n", nodeIdAddedStr1, nodeIdAddedStr2);
            SOPC_Free(nodeIdAddedStr1);
            SOPC_Free(nodeIdAddedStr2);
            int32_t comparison1 = -2;
            int32_t comparison2 = -2;
            SOPC_ReturnStatus status1 =
                SOPC_NodeId_Compare(&addNodeResp->Results[0].AddedNodeId, &newObjNodeId, &comparison1);
            SOPC_ReturnStatus status2 =
                SOPC_NodeId_Compare(&addNodeResp->Results[1].AddedNodeId, &newMetNodeId, &comparison2);
            test_results_set_service_result(SOPC_STATUS_OK == status1 && SOPC_STATUS_OK == status2 &&
                                            0 == comparison1 && 0 == comparison2);
        }
        else
        {
            test_results_set_service_result(false);
        }
    }
    else if (encType == &OpcUa_ServiceFault_EncodeableType)
    {
        printf("<Test_Server_Local_Service ERROR: unexpected ServiceFault with status %s\n ",
               SOPC_StatusCodeToString(((OpcUa_ServiceFault*) response)->ResponseHeader.ServiceResult));
        test_results_set_service_result(false);
    }
    else
    {
        SOPC_ASSERT(false && "Unexpected response type");
    }
}

static void SOPC_LocalServiceReadRespCallback(SOPC_EncodeableType* encType, void* response, uintptr_t appContext)
{
    if (encType == &OpcUa_ReadResponse_EncodeableType)
    {
        printf("<Test_Server_Local_Service: received local service ReadResponse \n");
        OpcUa_ReadResponse* readResp = (OpcUa_ReadResponse*) response;
        cptReadResps++;
        // Check context value is same as those provided with request
        SOPC_ASSERT(cptReadResps == appContext);
        if (cptReadResps <= 1)
        {
            SOPC_ASSERT(appContext == 1);
            test_results_set_service_result(
                test_read_request_response(readResp, readResp->ResponseHeader.ServiceResult, 0) ? true : false);
        }
        else
        {
            SOPC_ASSERT(appContext == 2);
            // Second read response is to test write effect (through read result) + including some new nodes
            test_results_set_service_result(tlibw_verify_response_remote(test_results_get_WriteRequest(), readResp));
        }
    }
    else if (encType == &OpcUa_ServiceFault_EncodeableType)
    {
        printf("<Test_Server_Local_Service ERROR: unexpected ServiceFault with status %s\n ",
               SOPC_StatusCodeToString(((OpcUa_ServiceFault*) response)->ResponseHeader.ServiceResult));
        test_results_set_service_result(false);
    }
    else
    {
        SOPC_ASSERT(false && "Unexpected response type");
    }
}

static void SOPC_LocalServiceNonRegRespCallback(SOPC_EncodeableType* encType, void* response, uintptr_t appContext)
{
    if (encType == &OpcUa_ReadResponse_EncodeableType)
    {
        SOPC_ASSERT(appContext == 12);
        printf("<Test_Server_Local_Service: received local service ReadResponse (with concurrent write) \n");
        OpcUa_ReadResponse* readResp = (OpcUa_ReadResponse*) response;
        for (int32_t i = 0; i < readResp->NoOfResults; i++)
        {
            // Access the read value, absence of errors with ASAN activated shows issue #1544 is fixed
            char* stringContent = SOPC_String_GetCString(&readResp->Results[i].Value.Value.String);
            printf("Read string value: '%s'\n", stringContent);
            SOPC_Free(stringContent);
        }
    }
    else if (encType == &OpcUa_WriteResponse_EncodeableType)
    {
        SOPC_ASSERT(appContext == 42);
        // count number of write responses
        (void) SOPC_Atomic_Int_Add(&nonRegWriteResponses, 1);
    }
}

// Non regression test for issue #1544 leading to access freed memory
// when using local read service on variable concurrently written
static void test_concurrent_write_read_non_reg(void)
{
    const uint32_t sleepTimeout = 50;
    // Loop timeout in milliseconds
    uint32_t loopTimeout = 5000;
    // Counter to stop waiting on timeout
    uint32_t loopCpt = 0;

    const size_t nbReadWrites = 5;
    const size_t nbReads = 1;
    // Note: we need a non-native type which has allocated memory that might be freed by server
    const SOPC_NodeId stringVar = SOPC_NODEID_NUMERIC(1, 1004);

    OpcUa_ReadRequest* readReq = NULL;
    OpcUa_WriteRequest* writeReq = NULL;
    SOPC_DataValue stringVarDv;
    SOPC_DataValue_Initialize(&stringVarDv);
    stringVarDv.Value.BuiltInTypeId = SOPC_String_Id;
    SOPC_String_Initialize(&stringVarDv.Value.Value.String);
    SOPC_ReturnStatus status = SOPC_String_AttachFromCstring(&stringVarDv.Value.Value.String, "Draw me a sheep");
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    for (size_t i = 0; i < nbReadWrites; i++)
    {
        // Prepare read <nbReads> times the string variable value
        readReq = SOPC_ReadRequest_Create(nbReads, OpcUa_TimestampsToReturn_Neither);
        SOPC_ASSERT(NULL != readReq);
        for (size_t j = 0; j < nbReads; j++)
        {
            status = SOPC_ReadRequest_SetReadValue(readReq, j, &stringVar, SOPC_AttributeId_Value, NULL);
            SOPC_ASSERT(SOPC_STATUS_OK == status);
        }
        // Prepare to write the string variable value
        writeReq = SOPC_WriteRequest_Create(1);
        SOPC_ASSERT(NULL != writeReq);
        status = SOPC_WriteRequest_SetWriteValue(writeReq, 0, &stringVar, SOPC_AttributeId_Value, NULL, &stringVarDv);
        SOPC_ASSERT(SOPC_STATUS_OK == status);
        // Call local services read and then write,
        // read is returning freed memory from address space on write prior fix
        status = SOPC_ServerHelper_LocalServiceAsyncCustom(&SOPC_LocalServiceNonRegRespCallback, readReq, 12);
        SOPC_ASSERT(SOPC_STATUS_OK == status);
        status = SOPC_ServerHelper_LocalServiceAsyncCustom(&SOPC_LocalServiceNonRegRespCallback, writeReq, 42);
        SOPC_ASSERT(SOPC_STATUS_OK == status);
    }

    /* Wait until all write responses are received */
    loopCpt = 0;
    while ((int32_t) nbReadWrites != SOPC_Atomic_Int_Get(&nonRegWriteResponses) &&
           loopCpt * sleepTimeout <= loopTimeout)
    {
        loopCpt++;
        SOPC_Sleep(sleepTimeout);
    }
    SOPC_ASSERT(loopCpt * sleepTimeout <= loopTimeout);
}

static bool checkGetEndpointsResponse(OpcUa_GetEndpointsResponse* getEndpointsResp)
{
    printf("<Test_Server_Local_Service: received GetEndpointsResponse \n");
    SOPC_String endpointUrl;
    SOPC_String_Initialize(&endpointUrl);
    SOPC_ReturnStatus testStatus = SOPC_String_AttachFromCstring(&endpointUrl, DEFAULT_ENDPOINT_URL);
    bool validEndpoints = true;

    if (testStatus != SOPC_STATUS_OK || getEndpointsResp->NoOfEndpoints <= 0)
    {
        // At least one endpoint shall be described with the correct endpoint URL
        validEndpoints = false;
    }
    for (int32_t idx = 0; idx < getEndpointsResp->NoOfEndpoints && validEndpoints != false; idx++)
    {
        validEndpoints = SOPC_String_Equal(&getEndpointsResp->Endpoints[idx].EndpointUrl, &endpointUrl);
    }

    OpcUa_GetEndpointsResponse_Clear(getEndpointsResp);
    SOPC_Free(getEndpointsResp);

    return validEndpoints;
}

/* Function to build the read service request message */
static void* getReadRequest_message(void)
{
    return read_new_read_request();
}

/* Function to build the verification read request */
static void* getReadRequest_verif_message(void)
{
    return tlibw_new_ReadRequest_check();
}

/*
 * Discovery Server records: RegisterServer2 sent through local services is not subject to the caller checks applied
 * to secure channels, which allows registering several ServerUris to check FindServersOnNetwork and FindServers.
 */

static const char* allServerCapabilities[] = {"DA", "HD",  "AC",  "HE",   "GDS", "LDS",
                                              "DI", "ADI", "FDI", "FDIC", "PLC", "S95"};
#define NB_ALL_SERVER_CAPABILITIES ((int32_t)(sizeof(allServerCapabilities) / sizeof(char*)))
static const char* ldsCapability[] = {"LDS"};
static const char* naCapability[] = {"NA"};

#define DISCOVERY_DEFAULT_URL "opc.tcp://localhost:4841"
#define DISCOVERY_OTHER_URL "opc.tcp://test:1000"

/* Expected content of a server returned by FindServersOnNetwork (name, url, capabilities)
 * or FindServers (uri, url) */
typedef struct
{
    const char* name;
    const char* uri;
    const char* url;
    const char** capabilities;
    int32_t nbCapabilities;
} expected_server;

static const expected_server server1 = {"TestServer1", "urn:S2OPC:TestServer1", DISCOVERY_DEFAULT_URL,
                                        allServerCapabilities, NB_ALL_SERVER_CAPABILITIES};
static const expected_server server1Updated = {"TestServer1", "urn:S2OPC:TestServer1", DISCOVERY_OTHER_URL,
                                               allServerCapabilities, NB_ALL_SERVER_CAPABILITIES};
/* Same ServerUri as server1 except for the case: distinct record (Part 3 4.2: case sensitive URI comparison) */
static const expected_server server1OtherCase = {"TESTSERVER1", "urn:S2OPC:TESTSERVER1", DISCOVERY_DEFAULT_URL,
                                                 naCapability, 1};
static const expected_server server2 = {"TestServer2", "urn:S2OPC:TestServer2", DISCOVERY_DEFAULT_URL, naCapability, 1};
static const expected_server server3 = {"TestServer3", "urn:S2OPC:TestServer3", DISCOVERY_DEFAULT_URL, ldsCapability,
                                        1};
/* Server itself, always returned last by FindServers when not filtered out */
static const expected_server serverSelf = {NULL, DEFAULT_APPLICATION_URI, DEFAULT_ENDPOINT_URL, NULL, 0};

/* Returns true if str is the C string expected */
static bool string_equal(const SOPC_String* str, const char* expected)
{
    const char* cStr = SOPC_String_GetRawCString(str);
    return NULL != cStr && 0 == strcmp(expected, cStr);
}

/* Allocates and fills an array of strings from C strings, returns NULL on failure */
static SOPC_String* new_string_array(const char** values, int32_t nbValues)
{
    SOPC_String* strings = NULL;
    if (nbValues > 0)
    {
        strings = SOPC_Calloc((size_t) nbValues, sizeof(SOPC_String));
    }
    SOPC_ReturnStatus status = (NULL == strings ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK);
    for (int32_t i = 0; SOPC_STATUS_OK == status && i < nbValues; i++)
    {
        status = SOPC_String_InitializeFromCString(&strings[i], values[i]);
    }
    if (SOPC_STATUS_OK != status && NULL != strings)
    {
        for (int32_t i = 0; i < nbValues; i++)
        {
            SOPC_String_Clear(&strings[i]);
        }
        SOPC_Free(strings);
        strings = NULL;
    }
    return strings;
}

/* Registers urn:S2OPC:<name> through local services.
 * Returns true if the service result and the mDNS configuration result are Good. */
static bool local_register_server2(const char* name,
                                   const char* url,
                                   const char** capabilities,
                                   int32_t nbCapabilities,
                                   bool isOnline)
{
    char uri[64] = {0};
    int res = snprintf(uri, sizeof(uri), "urn:S2OPC:%s", name);
    OpcUa_RegisterServer2Request* pReq = NULL;
    SOPC_ReturnStatus status = (res > 0 && (size_t) res < sizeof(uri) ? SOPC_STATUS_OK : SOPC_STATUS_NOK);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_EncodeableObject_Create(&OpcUa_RegisterServer2Request_EncodeableType, (void**) &pReq);
    }
    OpcUa_MdnsDiscoveryConfiguration* pMdnsConfig = NULL;
    if (SOPC_STATUS_OK == status)
    {
        OpcUa_RegisteredServer* pServ = &pReq->Server;
        pServ->ServerType = OpcUa_ApplicationType_Server;
        pServ->IsOnline = isOnline;
        pServ->NoOfServerNames = 1;
        pServ->ServerNames = SOPC_Calloc(1, sizeof(SOPC_LocalizedText));
        pServ->DiscoveryUrls = new_string_array(&url, 1);
        pReq->DiscoveryConfiguration = SOPC_Calloc(1, sizeof(SOPC_ExtensionObject));
        if (NULL == pServ->ServerNames || NULL == pServ->DiscoveryUrls || NULL == pReq->DiscoveryConfiguration)
        {
            status = SOPC_STATUS_OUT_OF_MEMORY;
        }
        else
        {
            SOPC_LocalizedText_Initialize(pServ->ServerNames);
            pServ->NoOfDiscoveryUrls = 1;
            SOPC_ExtensionObject_Initialize(pReq->DiscoveryConfiguration);
            pReq->NoOfDiscoveryConfiguration = 1;
            status = SOPC_String_InitializeFromCString(&pServ->ServerUri, uri);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_String_InitializeFromCString(&pServ->ProductUri, uri);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_String_InitializeFromCString(&pServ->ServerNames->defaultText, name);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_ExtensionObject_CreateObject(
                pReq->DiscoveryConfiguration, &OpcUa_MdnsDiscoveryConfiguration_EncodeableType, (void**) &pMdnsConfig);
        }
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_String_InitializeFromCString(&pMdnsConfig->MdnsServerName, name);
        }
        if (SOPC_STATUS_OK == status && nbCapabilities > 0)
        {
            pMdnsConfig->ServerCapabilities = new_string_array(capabilities, nbCapabilities);
            status = (NULL == pMdnsConfig->ServerCapabilities ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK);
            pMdnsConfig->NoOfServerCapabilities = (NULL == pMdnsConfig->ServerCapabilities ? 0 : nbCapabilities);
        }
    }

    bool ok = false;
    OpcUa_RegisterServer2Response* pResp = NULL;
    if (SOPC_STATUS_OK == status)
    {
        // Request is deallocated by the toolkit
        status = SOPC_ServerHelper_LocalServiceSync(pReq, (void**) &pResp);
        pReq = NULL;
    }
    if (SOPC_STATUS_OK == status)
    {
        ok = SOPC_IsGoodStatus(pResp->ResponseHeader.ServiceResult) && 1 == pResp->NoOfConfigurationResults &&
             SOPC_IsGoodStatus(pResp->ConfigurationResults[0]);
    }
    if (NULL != pReq)
    {
        SOPC_EncodeableObject_Delete(pReq->encodeableType, (void**) &pReq);
    }
    if (NULL != pResp)
    {
        SOPC_EncodeableObject_Delete(pResp->encodeableType, (void**) &pResp);
    }
    if (!ok)
    {
        printf("<Test_Server_Local_Service: RegisterServer2 %s isOnline=%d: NOK\n", name, (int) isOnline);
    }
    return ok;
}

/* Returns true if the server on network has the expected name, discovery URL and capabilities (in order) */
static bool is_expected_server_on_network(const OpcUa_ServerOnNetwork* server, const expected_server* expected)
{
    bool ok = string_equal(&server->ServerName, expected->name) && string_equal(&server->DiscoveryUrl, expected->url) &&
              expected->nbCapabilities == server->NoOfServerCapabilities;
    for (int32_t i = 0; ok && i < expected->nbCapabilities; i++)
    {
        ok = string_equal(&server->ServerCapabilities[i], expected->capabilities[i]);
    }
    return ok;
}

/* Sends a FindServersOnNetwork request through local services and checks the returned servers (in order).
 * When recordIds is not NULL it is filled with the record identifiers of the returned servers. */
static bool check_find_servers_on_network(const char* label,
                                          uint32_t startingRecordId,
                                          uint32_t maxRecordsToReturn,
                                          const char** capabilityFilter,
                                          int32_t nbCapabilityFilter,
                                          const expected_server* const* expectedServers,
                                          int32_t nbExpectedServers,
                                          uint32_t* recordIds)
{
    bool ok = false;
    OpcUa_FindServersOnNetworkRequest* pReq = NULL;
    OpcUa_FindServersOnNetworkResponse* pResp = NULL;
    SOPC_ReturnStatus status =
        SOPC_EncodeableObject_Create(&OpcUa_FindServersOnNetworkRequest_EncodeableType, (void**) &pReq);
    if (SOPC_STATUS_OK == status)
    {
        pReq->StartingRecordId = startingRecordId;
        pReq->MaxRecordsToReturn = maxRecordsToReturn;
        if (nbCapabilityFilter > 0)
        {
            pReq->ServerCapabilityFilter = new_string_array(capabilityFilter, nbCapabilityFilter);
            status = (NULL == pReq->ServerCapabilityFilter ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK);
            pReq->NoOfServerCapabilityFilter = (NULL == pReq->ServerCapabilityFilter ? 0 : nbCapabilityFilter);
        }
    }
    if (SOPC_STATUS_OK == status)
    {
        // Request is deallocated by the toolkit
        status = SOPC_ServerHelper_LocalServiceSync(pReq, (void**) &pResp);
        pReq = NULL;
    }
    if (SOPC_STATUS_OK == status && SOPC_IsGoodStatus(pResp->ResponseHeader.ServiceResult))
    {
        ok = (nbExpectedServers == pResp->NoOfServers);
        for (int32_t i = 0; ok && i < nbExpectedServers; i++)
        {
            ok = is_expected_server_on_network(&pResp->Servers[i], expectedServers[i]);
            if (NULL != recordIds)
            {
                recordIds[i] = pResp->Servers[i].RecordId;
            }
        }
    }
    if (NULL != pReq)
    {
        SOPC_EncodeableObject_Delete(pReq->encodeableType, (void**) &pReq);
    }
    if (NULL != pResp)
    {
        SOPC_EncodeableObject_Delete(pResp->encodeableType, (void**) &pResp);
    }
    if (!ok)
    {
        printf("<Test_Server_Local_Service: FindServersOnNetwork %s: NOK\n", label);
    }
    return ok;
}

/* Sends a FindServers request through local services and checks the returned servers (in order):
 * ApplicationUri and single discovery URL. */
static bool check_find_servers(const char* label,
                               const char** serverUris,
                               int32_t nbServerUris,
                               const expected_server* const* expectedServers,
                               int32_t nbExpectedServers)
{
    bool ok = false;
    OpcUa_FindServersRequest* pReq = NULL;
    OpcUa_FindServersResponse* pResp = NULL;
    SOPC_ReturnStatus status = SOPC_EncodeableObject_Create(&OpcUa_FindServersRequest_EncodeableType, (void**) &pReq);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_InitializeFromCString(&pReq->EndpointUrl, DISCOVERY_DEFAULT_URL);
    }
    if (SOPC_STATUS_OK == status && nbServerUris > 0)
    {
        pReq->ServerUris = new_string_array(serverUris, nbServerUris);
        status = (NULL == pReq->ServerUris ? SOPC_STATUS_OUT_OF_MEMORY : SOPC_STATUS_OK);
        pReq->NoOfServerUris = (NULL == pReq->ServerUris ? 0 : nbServerUris);
    }
    if (SOPC_STATUS_OK == status)
    {
        // Request is deallocated by the toolkit
        status = SOPC_ServerHelper_LocalServiceSync(pReq, (void**) &pResp);
        pReq = NULL;
    }
    if (SOPC_STATUS_OK == status && SOPC_IsGoodStatus(pResp->ResponseHeader.ServiceResult))
    {
        ok = (nbExpectedServers == pResp->NoOfServers);
        for (int32_t i = 0; ok && i < nbExpectedServers; i++)
        {
            const OpcUa_ApplicationDescription* server = &pResp->Servers[i];
            ok = string_equal(&server->ApplicationUri, expectedServers[i]->uri) && 1 == server->NoOfDiscoveryUrls &&
                 string_equal(&server->DiscoveryUrls[0], expectedServers[i]->url);
        }
    }
    if (NULL != pReq)
    {
        SOPC_EncodeableObject_Delete(pReq->encodeableType, (void**) &pReq);
    }
    if (NULL != pResp)
    {
        SOPC_EncodeableObject_Delete(pResp->encodeableType, (void**) &pResp);
    }
    if (!ok)
    {
        printf("<Test_Server_Local_Service: FindServers %s: NOK\n", label);
    }
    return ok;
}

/* Checks FindServersOnNetwork and FindServers with several records registered through local services */
static SOPC_ReturnStatus test_local_discovery_records(void)
{
    const expected_server* srv1[] = {&server1};
    const expected_server* srv1Self[] = {&server1, &serverSelf};
    const expected_server* srvSelf[] = {&serverSelf};
    const expected_server* srv1u[] = {&server1Updated};
    const expected_server* srv1uSelf[] = {&server1Updated, &serverSelf};
    const expected_server* srv1uc[] = {&server1Updated, &server1OtherCase};
    const expected_server* srv1ucSelf[] = {&server1Updated, &server1OtherCase, &serverSelf};
    const expected_server* srv1u2[] = {&server1Updated, &server2};
    const expected_server* srv1u2Self[] = {&server1Updated, &server2, &serverSelf};
    const expected_server* srv1u3[] = {&server1Updated, &server3};
    const expected_server* srv1u23[] = {&server1Updated, &server2, &server3};
    const expected_server* srv1u23Self[] = {&server1Updated, &server2, &server3, &serverSelf};
    const expected_server* srv23[] = {&server2, &server3};
    const expected_server* srv3[] = {&server3};
    const char* uris1[] = {"urn:S2OPC:TestServer1"};
    const char* uris3[] = {"urn:S2OPC:TestServer3"};
    const char* uris1Lower[] = {"urn:s2opc:testserver1"};
    const char* uris12[] = {"urn:S2OPC:TestServer1", "urn:S2OPC:TestServer2"};
    const char* uris123[] = {"urn:S2OPC:TestServer1", "urn:S2OPC:TestServer2", "urn:S2OPC:TestServer3"};
    uint32_t recordIds[3] = {0};

    // Remove the self registration done previously (urn:S2OPC:localhost)
    bool ok = local_register_server2("localhost", DISCOVERY_DEFAULT_URL, NULL, 0, false);
    ok = ok && check_find_servers_on_network("no record", 0, 0, NULL, 0, NULL, 0, NULL);
    ok = ok && check_find_servers("no record", NULL, 0, srvSelf, 1);

    // Register, unregister and update of 1 server
    ok = ok && local_register_server2("TestServer1", DISCOVERY_DEFAULT_URL, allServerCapabilities,
                                      NB_ALL_SERVER_CAPABILITIES, true);
    ok = ok && check_find_servers_on_network("1 record", 0, 0, NULL, 0, srv1, 1, NULL);
    ok = ok && check_find_servers("1 record", NULL, 0, srv1Self, 2);
    ok = ok && local_register_server2("TestServer1", DISCOVERY_DEFAULT_URL, allServerCapabilities,
                                      NB_ALL_SERVER_CAPABILITIES, false);
    ok = ok && check_find_servers_on_network("record removed", 0, 0, NULL, 0, NULL, 0, NULL);
    ok = ok && check_find_servers("record removed", NULL, 0, srvSelf, 1);
    ok = ok && local_register_server2("TestServer1", DISCOVERY_DEFAULT_URL, allServerCapabilities,
                                      NB_ALL_SERVER_CAPABILITIES, true);
    ok = ok && local_register_server2("TestServer1", DISCOVERY_OTHER_URL, allServerCapabilities,
                                      NB_ALL_SERVER_CAPABILITIES, true);
    ok = ok && check_find_servers_on_network("record updated", 0, 0, NULL, 0, srv1u, 1, NULL);
    ok = ok && check_find_servers("record updated", NULL, 0, srv1uSelf, 2);

    // ServerUris differing only by case are distinct records (Part 3 4.2: case sensitive URI comparison)
    ok = ok && local_register_server2("TESTSERVER1", DISCOVERY_DEFAULT_URL, naCapability, 1, true);
    ok = ok && check_find_servers_on_network("other case record", 0, 0, NULL, 0, srv1uc, 2, NULL);
    ok = ok && check_find_servers("other case record", NULL, 0, srv1ucSelf, 3);
    ok = ok && check_find_servers("filter server 1 exact case", uris1, 1, srv1u, 1);
    ok = ok && check_find_servers("filter server 1 other case", uris1Lower, 1, NULL, 0);
    ok = ok && local_register_server2("TESTSERVER1", DISCOVERY_DEFAULT_URL, NULL, 0, false);
    ok = ok && check_find_servers_on_network("other case record removed", 0, 0, NULL, 0, srv1u, 1, NULL);
    ok = ok && check_find_servers("other case record removed", NULL, 0, srv1uSelf, 2);

    // 3 servers with all, unknown ("NA") and "LDS" only capabilities
    ok = ok && local_register_server2("TestServer2", DISCOVERY_DEFAULT_URL, naCapability, 1, true);
    ok = ok && check_find_servers_on_network("2 records", 0, 0, NULL, 0, srv1u2, 2, NULL);
    ok = ok && check_find_servers("2 records", NULL, 0, srv1u2Self, 3);
    ok = ok && local_register_server2("TestServer3", DISCOVERY_DEFAULT_URL, ldsCapability, 1, true);
    ok = ok && check_find_servers_on_network("3 records", 0, 0, NULL, 0, srv1u23, 3, recordIds);
    ok = ok && recordIds[0] < recordIds[1] && recordIds[1] < recordIds[2];

    // Capability filter
    ok = ok && check_find_servers_on_network("all capabilities filter", 0, 0, allServerCapabilities,
                                             NB_ALL_SERVER_CAPABILITIES, srv1u, 1, NULL);
    ok = ok && check_find_servers_on_network("LDS capability filter", 0, 0, ldsCapability, 1, srv1u3, 2, NULL);

    // Starting record identifier and maximum number of records
    ok = ok && check_find_servers_on_network("start record 1", recordIds[0], 0, NULL, 0, srv1u23, 3, NULL);
    ok = ok && check_find_servers_on_network("start record 2", recordIds[1], 0, NULL, 0, srv23, 2, NULL);
    ok = ok && check_find_servers_on_network("start record 3", recordIds[2], 0, NULL, 0, srv3, 1, NULL);
    ok = ok && check_find_servers_on_network("start record 3 + 1", recordIds[2] + 1, 0, NULL, 0, NULL, 0, NULL);
    ok = ok && check_find_servers_on_network("start record 3 max 1", recordIds[2], 1, NULL, 0, srv3, 1, NULL);
    ok = ok && check_find_servers_on_network("start record 2 max 1", recordIds[1], 1, NULL, 0, srv23, 1, NULL);
    ok = ok && check_find_servers_on_network("start record 2 max 2", recordIds[1], 2, NULL, 0, srv23, 2, NULL);
    ok = ok && check_find_servers_on_network("max 1", 0, 1, NULL, 0, srv1u, 1, NULL);
    ok = ok && check_find_servers_on_network("max 2", 0, 2, NULL, 0, srv1u2, 2, NULL);
    ok = ok && check_find_servers_on_network("max 3", 0, 3, NULL, 0, srv1u23, 3, NULL);

    // FindServers: registered servers then self, filtered by ServerUri
    ok = ok && check_find_servers("no filter", NULL, 0, srv1u23Self, 4);
    ok = ok && check_find_servers("filter server 1", uris1, 1, srv1u, 1);
    ok = ok && check_find_servers("filter server 3", uris3, 1, srv3, 1);
    ok = ok && check_find_servers("filter servers 1 and 2", uris12, 2, srv1u2, 2);
    ok = ok && check_find_servers("filter servers 1, 2 and 3", uris123, 3, srv1u23, 3);

    // Unregister all servers
    ok = ok && local_register_server2("TestServer1", DISCOVERY_DEFAULT_URL, NULL, 0, false);
    ok = ok && local_register_server2("TestServer2", DISCOVERY_DEFAULT_URL, NULL, 0, false);
    ok = ok && local_register_server2("TestServer3", DISCOVERY_DEFAULT_URL, NULL, 0, false);
    ok = ok && check_find_servers_on_network("all records removed", 0, 0, NULL, 0, NULL, 0, NULL);
    ok = ok && check_find_servers("all records removed", NULL, 0, srvSelf, 1);

    return ok ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
}

static SOPC_ReturnStatus addNodesForCustomDataTypeTests(SOPC_AddressSpace* address_space,
                                                        SOPC_AddressSpace_Node* varNodeCustomDT,
                                                        SOPC_AddressSpace_Node* customDefaultBinaryNode,
                                                        SOPC_AddressSpace_Node* customDTNode,
                                                        SOPC_AddressSpace_Node* varNodeCustomDT2,
                                                        SOPC_AddressSpace_Node* custom2DefaultBinaryNode,
                                                        SOPC_AddressSpace_Node* varNodeStructDT)
{
    // Init is necessary to manage correctly clear in case of read only / not read only address space
    SOPC_AddressSpace_Node_Initialize(address_space, varNodeCustomDT, OpcUa_NodeClass_Variable);
    SOPC_AddressSpace_Node_Initialize(address_space, customDefaultBinaryNode, OpcUa_NodeClass_Object);
    SOPC_AddressSpace_Node_Initialize(address_space, customDTNode, OpcUa_NodeClass_DataType);
    SOPC_AddressSpace_Node_Initialize(address_space, varNodeCustomDT2, OpcUa_NodeClass_Variable);
    SOPC_AddressSpace_Node_Initialize(address_space, custom2DefaultBinaryNode, OpcUa_NodeClass_Object);
    SOPC_AddressSpace_Node_Initialize(address_space, varNodeStructDT, OpcUa_NodeClass_Variable);

    if (SOPC_AddressSpace_AreReadOnlyNodes(address_space))
    {
        return SOPC_STATUS_OK;
    }

    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    // Add a variable node with custom DataType
    OpcUa_VariableNode* varNode = &varNodeCustomDT->data.variable;
    OpcUa_VariableNode_Initialize(varNode);
    varNode->NodeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1, .Data.Numeric = 421000};
    varNode->NodeClass = OpcUa_NodeClass_Variable;
    varNode->DataType = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1, .Data.Numeric = OpcUaId_Custom_CustomDataType};
    varNode->ValueRank = -2; // Any
    status = SOPC_AddressSpace_Append(address_space, varNodeCustomDT);

    if (SOPC_STATUS_OK == status)
    {
        // Add the "Default Binary" node that references the custom DataType
        OpcUa_ObjectNode* objNode = &customDefaultBinaryNode->data.object;
        OpcUa_ObjectNode_Initialize(objNode);
        objNode->NodeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1,
                                        .Data.Numeric = OpcUaId_Custom_CustomDataType_Encoding_DefaultBinary};
        objNode->NodeClass = OpcUa_NodeClass_Object;

        objNode->References = SOPC_Calloc(1, sizeof(OpcUa_ReferenceNode));
        SOPC_ASSERT(NULL != objNode->References);
        objNode->NoOfReferences = 1;
        OpcUa_ReferenceNode* refNode = &objNode->References[0];
        OpcUa_ReferenceNode_Initialize(refNode);
        refNode->ReferenceTypeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 0, .Data.Numeric = OpcUaId_HasEncoding};
        refNode->IsInverse = true;
        refNode->TargetId = (SOPC_ExpandedNodeId){
            {SOPC_IdentifierType_Numeric, 1, .Data.Numeric = OpcUaId_Custom_CustomDataType}, {0}, 0};
        status = SOPC_AddressSpace_Append(address_space, customDefaultBinaryNode);
    }

    if (SOPC_STATUS_OK == status)
    {
        // Add the "DataType" node that references the Structure DataType
        OpcUa_DataTypeNode* dtNode = &customDTNode->data.data_type;
        OpcUa_DataTypeNode_Initialize(dtNode);
        dtNode->NodeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1, .Data.Numeric = OpcUaId_Custom_CustomDataType};
        dtNode->NodeClass = OpcUa_NodeClass_DataType;

        dtNode->References = SOPC_Calloc(1, sizeof(OpcUa_ReferenceNode));
        SOPC_ASSERT(NULL != dtNode->References);
        dtNode->NoOfReferences = 1;
        OpcUa_ReferenceNode* refNode = &dtNode->References[0];
        OpcUa_ReferenceNode_Initialize(refNode);
        refNode->ReferenceTypeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 0, .Data.Numeric = OpcUaId_HasSubtype};
        refNode->IsInverse = true;
        refNode->TargetId =
            (SOPC_ExpandedNodeId){{SOPC_IdentifierType_Numeric, 0, .Data.Numeric = OpcUaId_Structure}, {0}, 0};
        status = SOPC_AddressSpace_Append(address_space, customDTNode);
    }

    if (SOPC_STATUS_OK == status)
    {
        // Add a variable node with custom DataType2
        OpcUa_VariableNode* varNode2 = &varNodeCustomDT2->data.variable;
        OpcUa_VariableNode_Initialize(varNode2);
        varNode2->NodeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1, .Data.Numeric = 421000 * 2};
        varNode2->NodeClass = OpcUa_NodeClass_Variable;
        varNode2->DataType =
            (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1, .Data.Numeric = OpcUaId_Custom_CustomDataType * 2};
        varNode2->ValueRank = -1;
        status = SOPC_AddressSpace_Append(address_space, varNodeCustomDT2);
    }

    if (SOPC_STATUS_OK == status)
    {
        // Add the "Default Binary" node that references the custom 2 DataType
        // (without DataType node in nodeset => ok for variable with exact type)
        OpcUa_ObjectNode* objNode = &custom2DefaultBinaryNode->data.object;
        OpcUa_ObjectNode_Initialize(objNode);
        objNode->NodeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1,
                                        .Data.Numeric = OpcUaId_Custom_CustomDataType_Encoding_DefaultBinary * 2};
        objNode->NodeClass = OpcUa_NodeClass_Object;

        objNode->References = SOPC_Calloc(1, sizeof(OpcUa_ReferenceNode));
        SOPC_ASSERT(NULL != objNode->References);
        objNode->NoOfReferences = 1;
        OpcUa_ReferenceNode* refNode = &objNode->References[0];
        OpcUa_ReferenceNode_Initialize(refNode);
        refNode->ReferenceTypeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 0, .Data.Numeric = OpcUaId_HasEncoding};
        refNode->IsInverse = true;
        refNode->TargetId = (SOPC_ExpandedNodeId){
            {SOPC_IdentifierType_Numeric, 1, .Data.Numeric = OpcUaId_Custom_CustomDataType * 2}, {0}, 0};
        status = SOPC_AddressSpace_Append(address_space, custom2DefaultBinaryNode);
    }

    // Add a variable node with abstract Structure DT
    if (SOPC_STATUS_OK == status)
    {
        varNode = &varNodeStructDT->data.variable;
        OpcUa_VariableNode_Initialize(varNode);
        varNode->NodeId = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 1, .Data.Numeric = 421001};
        varNode->NodeClass = OpcUa_NodeClass_Variable;
        varNode->DataType = (SOPC_NodeId){SOPC_IdentifierType_Numeric, 0, .Data.Numeric = OpcUaId_Structure};
        varNode->ValueRank = -3; // ScalarOrOneDimension
        status = SOPC_AddressSpace_Append(address_space, varNodeStructDT);
    }
    return status;
}

static SOPC_ReturnStatus check_writeCustomDataType(const SOPC_AddressSpace* address_space,
                                                   SOPC_AddressSpace_Node* varNodeCustomDT,
                                                   SOPC_AddressSpace_Node* varNodeCustomDT2,
                                                   SOPC_AddressSpace_Node* varNodeStructDT)
{
    if (SOPC_AddressSpace_AreReadOnlyNodes(address_space))
    {
        return SOPC_STATUS_OK;
    }
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    // Create an extension object of an unreferenced encodeable type
    SOPC_ExtensionObject extObj;
    SOPC_ExtensionObject_Initialize(&extObj);

    OpcUa_Custom_CustomDataType* instCDT = NULL;

    status = SOPC_ExtensionObject_CreateObject(&extObj, &OpcUa_Custom_CustomDataType_EncodeableType, (void**) &instCDT);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    instCDT->fieldb = true;
    instCDT->fieldu = 1000;

    // Encode the extension object into a buffer (success since it contains direct reference to encType)
    SOPC_Buffer* buf = SOPC_Buffer_Create(1024);
    SOPC_ASSERT(NULL != buf);
    status = SOPC_ExtensionObject_Write(&extObj, buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Clear extension object content
    SOPC_ExtensionObject_Clear(&extObj);

    // Read the extension object from buffer (decoder not available => ByteString format retrieved)
    status = SOPC_Buffer_SetPosition(buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    status = SOPC_ExtensionObject_Read(&extObj, buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    SOPC_ASSERT(extObj.Encoding == SOPC_ExtObjBodyEncoding_ByteString);

    // Write the extension object into the node with compatible DataType (expecting OK)
    SOPC_DataValue dataValue;
    SOPC_DataValue_Initialize(&dataValue);
    dataValue.Value.BuiltInTypeId = SOPC_ExtensionObject_Id;
    dataValue.Value.ArrayType = SOPC_VariantArrayType_SingleValue;
    dataValue.Value.Value.ExtObject = &extObj;
    OpcUa_WriteRequest* writeRequest = SOPC_WriteRequest_Create(8);
    SOPC_ASSERT(NULL != writeRequest);
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 0, &varNodeCustomDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Write the custom data type object into a compatible abstract DataType (expecting OK)
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 1, &varNodeStructDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Modify TypeId for custom 2 DT encoding Default Binary node
    extObj.TypeId.NodeId.Data.Numeric = OpcUaId_Custom_CustomDataType_Encoding_DefaultBinary * 2;

    // Write the extension object into the node with compatible DataType2 (expecting OK)
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 2, &varNodeCustomDT2->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Write the custom data type object into a compatible abstract DataType2 (expecting NOK)
    // note: type is compatible but since custom 2 DataType node is not present in nodeset
    //       we are not able to consider it a subtype of structure
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 3, &varNodeStructDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    SOPC_ExtensionObject_Clear(&extObj);
    SOPC_DataValue_Initialize(&dataValue);

    dataValue.Value.BuiltInTypeId = SOPC_ExtensionObject_Id;
    dataValue.Value.ArrayType = SOPC_VariantArrayType_Array;
    dataValue.Value.Value.Array.Length = 0;
    // Write an empty array into the node with compatible DataType (expecting OK)
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 4, &varNodeCustomDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    dataValue.Value.Value.Array.Length = 2;
    dataValue.Value.Value.Array.Content.ExtObjectArr = SOPC_Calloc(2, sizeof(SOPC_ExtensionObject));
    SOPC_ASSERT(NULL != dataValue.Value.Value.Array.Content.ExtObjectArr);

    status = SOPC_Buffer_SetPosition(buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    status = SOPC_ExtensionObject_Read(&dataValue.Value.Value.Array.Content.ExtObjectArr[0], buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    status = SOPC_Buffer_SetPosition(buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);
    status = SOPC_ExtensionObject_Read(&dataValue.Value.Value.Array.Content.ExtObjectArr[1], buf, 0);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Write an array with 2 elements with expected DataType into the node with compatible DataType (expecting OK)
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 5, &varNodeCustomDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Modify TypeId for custom 2 DT encoding Default Binary node for second element in array
    dataValue.Value.Value.Array.Content.ExtObjectArr[1].TypeId.NodeId.Data.Numeric =
        OpcUaId_Custom_CustomDataType_Encoding_DefaultBinary * 2;

    // Write an array with 2 elements with different DataType into the node with custom DataType (expecting NOK)
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 6, &varNodeCustomDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    // Write an array with 2 elements with different DataType into the node with Strucutre DataType (expecting OK)
    status = SOPC_WriteRequest_SetWriteValue(writeRequest, 7, &varNodeStructDT->data.variable.NodeId,
                                             SOPC_AttributeId_Value, NULL, &dataValue);
    SOPC_ASSERT(SOPC_STATUS_OK == status);

    SOPC_DataValue_Clear(&dataValue);

    OpcUa_WriteResponse* writeResp = NULL;
    status = SOPC_ServerHelper_LocalServiceSync(writeRequest, (void**) &writeResp);

    if (SOPC_STATUS_OK == status)
    {
        // [0]: Write custom object into same custom DataType variable node shall succeed
        // [1]: Write custom object into abstract Structure DataType will succeed because
        //      custom DataType node exists and is a subtype of abstract Structure DataType
        // [2]: Write custom object 2 into exact same custom 2 DataType variable node shall succeed
        // [3]: Write custom object 2 into abstract Structure DataType will fail since we cannot resolve
        //      it in nodeset (custom 2 DataType node is not present thus type resolution cannot succeed)
        // [4]: Write empty array into custom DataType variable node shall succeed
        // [5]: Write array with 2 custom objects into same custom DataType variable node shall succeed
        // [6]: Write array with 2 different DataType into custom Datatype variable node shall fail
        // [7]: Write array with 2 different DataType into abstract Structure Datatype variable node shall succeed
        if (SOPC_IsGoodStatus(writeResp->ResponseHeader.ServiceResult) && SOPC_IsGoodStatus(writeResp->Results[0]) &&
            SOPC_IsGoodStatus(writeResp->Results[1]) && SOPC_IsGoodStatus(writeResp->Results[2]) &&
            !SOPC_IsGoodStatus(writeResp->Results[3]) && SOPC_IsGoodStatus(writeResp->Results[4]) &&
            SOPC_IsGoodStatus(writeResp->Results[5]) && !SOPC_IsGoodStatus(writeResp->Results[6]) &&
            SOPC_IsGoodStatus(writeResp->Results[7]))
        {
            status = SOPC_STATUS_OK;
        }
        else
        {
            status = SOPC_STATUS_INVALID_STATE;
        }
    }

    if (NULL != writeResp)
    {
        SOPC_EncodeableObject_Delete(writeResp->encodeableType, (void**) &writeResp);
    }
    SOPC_Buffer_Delete(buf);

    return status;
}

static SOPC_ReturnStatus check_readDataTypeDefinition(const SOPC_AddressSpace* address_space)
{
    if (SOPC_AddressSpace_AreReadOnlyNodes(address_space))
    {
        return SOPC_STATUS_OK;
    }
    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    OpcUa_ReadRequest* readReq = SOPC_ReadRequest_Create(3, OpcUa_TimestampsToReturn_Neither);
    const SOPC_NodeId structureDTid = SOPC_NODEID_NS0_NUMERIC(OpcUaId_ComplexNumberType);
    const SOPC_NodeId enumDTid = SOPC_NODEID_NS0_NUMERIC(OpcUaId_SecurityTokenRequestType);
    const SOPC_NodeId abstractStructureDTid = SOPC_NODEID_NS0_NUMERIC(OpcUaId_Structure);

    status = SOPC_STATUS_OUT_OF_MEMORY;
    if (NULL != readReq)
    {
        status = SOPC_ReadRequest_SetReadValue(readReq, 0, &structureDTid, SOPC_AttributeId_DataTypeDefinition, NULL);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ReadRequest_SetReadValue(readReq, 1, &enumDTid, SOPC_AttributeId_DataTypeDefinition, NULL);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ReadRequest_SetReadValue(readReq, 2, &abstractStructureDTid, SOPC_AttributeId_DataTypeDefinition,
                                               NULL);
    }

    OpcUa_ReadResponse* readResp = NULL;
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_LocalServiceSync(readReq, (void**) &readResp);
    }

    OpcUa_StructureDefinition* structureDT = NULL;
    OpcUa_EnumDefinition* enumDT = NULL;

    // Check: [0] and [1] have attributed defined and [2] has not (abstract structure type)
    if (SOPC_STATUS_OK == status && SOPC_IsGoodStatus(readResp->ResponseHeader.ServiceResult) &&
        SOPC_IsGoodStatus(readResp->Results[0].Status) && SOPC_IsGoodStatus(readResp->Results[1].Status) &&
        OpcUa_BadAttributeIdInvalid == readResp->Results[2].Status)
    {
        // Check: [0] is a StructureDefinition value and store it in structureDT
        if (SOPC_VariantArrayType_SingleValue == readResp->Results[0].Value.ArrayType &&
            SOPC_ExtensionObject_Id == readResp->Results[0].Value.BuiltInTypeId &&
            SOPC_ExtObjBodyEncoding_Object == readResp->Results[0].Value.Value.ExtObject->Encoding &&
            &OpcUa_StructureDefinition_EncodeableType ==
                readResp->Results[0].Value.Value.ExtObject->Body.Object.ObjType)
        {
            structureDT = (OpcUa_StructureDefinition*) readResp->Results[0].Value.Value.ExtObject->Body.Object.Value;
        }
        else
        {
            status = SOPC_STATUS_INVALID_STATE;
        }

        // Check:  [1] is an EnumDefinition value and store it in enumDT
        if (SOPC_STATUS_OK == status && SOPC_VariantArrayType_SingleValue == readResp->Results[1].Value.ArrayType &&
            SOPC_ExtensionObject_Id == readResp->Results[1].Value.BuiltInTypeId &&
            SOPC_ExtObjBodyEncoding_Object == readResp->Results[1].Value.Value.ExtObject->Encoding &&
            &OpcUa_StructureDefinition_EncodeableType ==
                readResp->Results[0].Value.Value.ExtObject->Body.Object.ObjType)
        {
            enumDT = (OpcUa_EnumDefinition*) readResp->Results[1].Value.Value.ExtObject->Body.Object.Value;
        }
        else
        {
            status = SOPC_STATUS_INVALID_STATE;
        }
    }
    else
    {
        status = SOPC_STATUS_NOK;
    }
    // Check structureDT content for ComplexNumberType
    if (SOPC_STATUS_OK == status)
    {
        const SOPC_NodeId complexNumberDTdefaultBinaryId = {
            SOPC_IdentifierType_Numeric, OPCUA_NAMESPACE_INDEX,
            .Data.Numeric = OpcUaId_ComplexNumberType_Encoding_DefaultBinary};
        const SOPC_NodeId floatDTid = SOPC_NODEID_NS0_NUMERIC(OpcUaId_Float);

        if (!SOPC_NodeId_Equal(&structureDT->DefaultEncodingId, &complexNumberDTdefaultBinaryId))
        {
            status = SOPC_STATUS_NOK;
        }
        if (SOPC_STATUS_OK == status && !SOPC_NodeId_Equal(&structureDT->BaseDataType, &abstractStructureDTid))
        {
            status = SOPC_STATUS_NOK;
        }
        if (SOPC_STATUS_OK == status && OpcUa_StructureType_Structure == structureDT->StructureType &&
            2 != structureDT->NoOfFields)
        {
            status = SOPC_STATUS_NOK;
        }

        if (SOPC_STATUS_OK == status)
        {
            OpcUa_StructureField* field = &structureDT->Fields[0];
            if (0 != strcmp("Real", SOPC_String_GetRawCString(&field->Name)))
            {
                status = SOPC_STATUS_NOK;
            }
            if (SOPC_STATUS_OK != status || !SOPC_NodeId_Equal(&field->DataType, &floatDTid))
            {
                status = SOPC_STATUS_NOK;
            }
        }
        if (SOPC_STATUS_OK == status)
        {
            OpcUa_StructureField* field = &structureDT->Fields[1];
            if (0 != strcmp("Imaginary", SOPC_String_GetRawCString(&field->Name)))
            {
                status = SOPC_STATUS_NOK;
            }
            if (SOPC_STATUS_OK != status || !SOPC_NodeId_Equal(&field->DataType, &floatDTid))
            {
                status = SOPC_STATUS_NOK;
            }
        }
    }

    // Check enumDT content for SecurityTokenRequestType
    if (SOPC_STATUS_OK == status)
    {
        if (SOPC_STATUS_OK == status && 2 != enumDT->NoOfFields)
        {
            status = SOPC_STATUS_NOK;
        }

        if (SOPC_STATUS_OK == status)
        {
            OpcUa_EnumField* field = &enumDT->Fields[0];
            if (0 != strcmp("Issue", SOPC_String_GetRawCString(&field->Name)) || 0 != field->Value)
            {
                status = SOPC_STATUS_NOK;
            }
        }
        if (SOPC_STATUS_OK == status)
        {
            OpcUa_EnumField* field = &enumDT->Fields[1];
            if (0 != strcmp("Renew", SOPC_String_GetRawCString(&field->Name)) || 1 != field->Value)
            {
                status = SOPC_STATUS_NOK;
            }
        }
    }

    if (NULL != readResp)
    {
        SOPC_EncodeableObject_Delete(readResp->encodeableType, (void**) &readResp);
    }
    return status;
}

static bool FindAndCheckReference(const OpcUa_BrowseResult* result,
                                  const SOPC_Boolean isForward,
                                  const SOPC_NodeId* refType,
                                  const SOPC_NodeId* refTarget)
{
    bool res = false;
    int32_t i = 0;
    while (!res && i < result->NoOfReferences)
    {
        OpcUa_ReferenceDescription* ref = &result->References[i];
        if (isForward == ref->IsForward)
        {
            bool isRefType = SOPC_NodeId_Equal(refType, &ref->ReferenceTypeId);
            if (isRefType)
            {
                res = SOPC_NodeId_Equal(refTarget, &ref->NodeId.NodeId);
            }
        }
        i++;
    }
    return res;
}

/***
 * \brief Browse \p nodeId and copy the browse result into \p result
 */
static SOPC_ReturnStatus BrowseOneNode(const SOPC_NodeId* nodeId, OpcUa_BrowseResult* result)
{
    SOPC_ReturnStatus status = SOPC_STATUS_OUT_OF_MEMORY;
    OpcUa_BrowseRequest* browseRequest = NULL;
    OpcUa_BrowseResponse* browseResponse = NULL;
    browseRequest = SOPC_BrowseRequest_Create(1, 0, NULL);

    char* nodeIdStr = SOPC_NodeId_ToCString(nodeId);
    printf("<Test_Server_Local_Service: BrowseOneNode: Browsing references for node'%s' ...\n", nodeIdStr);
    SOPC_Free(nodeIdStr);
    nodeIdStr = NULL;

    if (NULL != browseRequest)
    {
        status = SOPC_BrowseRequest_SetBrowseDescription(
            browseRequest, 0, nodeId, OpcUa_BrowseDirection_Both, NULL, true, 0,
            OpcUa_BrowseResultMask_ReferenceTypeId | OpcUa_BrowseResultMask_IsForward |
                OpcUa_BrowseResultMask_TargetInfo);
    }
    else
    {
        printf("<Test_Server_Local_Service: BrowseOneNode: Failed to create browseRequest (outOfMemory)\n");
        status = SOPC_STATUS_OUT_OF_MEMORY;
    }

    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_LocalServiceSync(browseRequest, (void**) &browseResponse);
    }
    else
    {
        printf(
            "<Test_Server_Local_Service: BrowseOneNode: Failed to configure browseRequest, with status = "
            "%d\n",
            status);
    }

    // Extract references
    if (SOPC_STATUS_OK == status)
    {
        if (SOPC_IsGoodStatus(browseResponse->ResponseHeader.ServiceResult) && 1 == browseResponse->NoOfResults)
        {
            status = SOPC_EncodeableObject_Move(result, &browseResponse->Results[0]);
            if (SOPC_STATUS_OK != status)
            {
                printf(
                    "<Test_Server_Local_Service: BrowseOneNode: Failed to copy result (encObject) with status = %d\n",
                    status);
            }
        }
        else
        {
            printf("<Test_Server_Local_Service: BrowseOneNode: Unexpected BROWSE service result :  %s",
                   SOPC_StatusCodeToString(browseResponse->ResponseHeader.ServiceResult));
            status = SOPC_STATUS_NOK;
        }
    }
    else
    {
        printf(
            "<Test_Server_Local_Service: BrowseOneNode: Failed to execute local BROWSE, with status = "
            "%d\n",
            status);
    }
    // Free memory
    if (NULL != browseResponse)
    {
        SOPC_EncodeableObject_Delete(browseResponse->encodeableType, (void**) &browseResponse);
    }
    return status;
}

static SOPC_ReturnStatus check_references_added_node(const SOPC_NodeId* nodeId, const SOPC_NodeId* refToParentTypeId)
{
    // Browse
    OpcUa_BrowseResult* result = NULL;
    SOPC_ReturnStatus status = SOPC_EncodeableObject_Create(&OpcUa_BrowseResult_EncodeableType, (void**) &result);
    if (SOPC_STATUS_OK == status && NULL != result)
    {
        status = BrowseOneNode(nodeId, result);
        if (SOPC_STATUS_OK != status)
        {
            if (result != NULL)
            {
                SOPC_EncodeableObject_Delete(result->encodeableType, (void**) &result);
            }
            return status;
        }
    }
    else
    {
        status = (NULL == result ? SOPC_STATUS_OUT_OF_MEMORY : status);
        printf(
            "<Test_Server_Local_Service: check_references_added_node: Failed to create BrowseResult encodeableObject. "
            "status = %d \n",
            status);
        return status;
    }
    // Check references
    if (SOPC_IsGoodStatus(result->StatusCode))
    {
        if (result->NoOfReferences == 1) // Method (no TypeDef reference)
        {
            OpcUa_ReferenceDescription* ref = &result->References[0];
            bool res = SOPC_NodeId_Equal(refToParentTypeId, &ref->ReferenceTypeId);
            status = res ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
            if (SOPC_STATUS_OK != status)
            {
                printf(
                    "<Test_Server_Local_Service: check_references_added_node (Method): Unexpected references. Expected "
                    ": i=%d "
                    "Results : i=%d\n",
                    refToParentTypeId->Data.Numeric, ref->ReferenceTypeId.Data.Numeric);
            }
        }
        else if (result->NoOfReferences == NB_OF_REFERENCES_DIALOG_CONDITION) // Object: DialogCondition
        {
            // Find and check HasTypeDef (forward)
            bool resHasTypeDef = FindAndCheckReference(result, true, &HasTypeDefinitionId, &DialogConditionType);

            // Find and check RefToParent (inverse)
            bool resInverseRefToParent = FindAndCheckReference(result, false, refToParentTypeId, &ObjectsFolder);

            // Find and check(number) RefToChild (Aggregates + forward)
            int32_t nbOfRefToChild = 0;
            int32_t i = 0;
            while (i < result->NoOfReferences)
            {
                OpcUa_ReferenceDescription* ref = &result->References[i];
                if (ref->IsForward)
                {
                    bool isHasPropertyType = SOPC_NodeId_Equal(&HasPropertyType, &ref->ReferenceTypeId);
                    bool isHasComponentTypeId = SOPC_NodeId_Equal(&HasComponentTypeId, &ref->ReferenceTypeId);
                    if (isHasPropertyType || isHasComponentTypeId)
                    {
                        nbOfRefToChild++;
                    }
                }
                i++;
            }
            bool resRefToChild = (nbOfRefToChild == NB_OF_CHILD_DIALOG_CONDITION) ? true : false;

            // EnabledState is defined into the SubType DialogConditionType, but is also defined into the
            // overtype ConditionType. Only the EnabledState of DialogConditionType must be instantiated/added.
            // Check subtype effect on EnabledState:
            // 1. nbEnabledState unicity (Only one node with *EnabledStateQName* browse name)
            // 2. Add EnabledState from DialogConditionType (The one with number of references =
            // NB_OF_REFERENCE_DIALOG_COND_TYPE_ENABLED_STATE). EnabledState from ConditionType has many more references
            i = 0;
            bool resEnabledState = false;
            uint8_t nbEnabledState = 0;
            while (i < result->NoOfReferences)
            {
                OpcUa_ReferenceDescription* ref = &result->References[i];
                if (ref->IsForward)
                {
                    bool isHasComponentTypeId = SOPC_NodeId_Equal(&HasComponentTypeId, &ref->ReferenceTypeId);
                    if (isHasComponentTypeId)
                    {
                        int comparison = -2;
                        SOPC_QualifiedName_Compare(&ref->BrowseName, &EnabledStateQName, &comparison);
                        // EnableState reference
                        if (0 == comparison)
                        {
                            // Check unicity of EnableState
                            nbEnabledState++;

                            // Browse
                            OpcUa_BrowseResult* resultEnabledState = NULL;
                            SOPC_ReturnStatus stCode = SOPC_EncodeableObject_Create(&OpcUa_BrowseResult_EncodeableType,
                                                                                    (void**) &resultEnabledState);
                            if (SOPC_STATUS_OK == stCode)
                            {
                                stCode = BrowseOneNode(&ref->NodeId.NodeId, resultEnabledState);
                            }
                            else
                            {
                                printf(
                                    "<Test_Server_Local_Service: check_references_added_node (Object): Failed to "
                                    "create "
                                    "EnabledState BrowseResult encodeableObject. "
                                    "stCode = %d \n",
                                    stCode);
                            }
                            // Check references
                            if (SOPC_STATUS_OK == stCode)
                            {
                                if (SOPC_IsGoodStatus(resultEnabledState->StatusCode))
                                {
                                    resEnabledState = (resultEnabledState->NoOfReferences ==
                                                       NB_OF_REFERENCE_DIALOG_COND_TYPE_ENABLED_STATE)
                                                          ? true
                                                          : false;
                                }
                            }
                            else
                            {
                                printf(
                                    "<Test_Server_Local_Service: check_references_added_node (Object): Failed to "
                                    "browse "
                                    "EnabledState stCode = % d \n",
                                    stCode);
                            }
                            if (resultEnabledState != NULL)
                            {
                                SOPC_EncodeableObject_Delete(resultEnabledState->encodeableType,
                                                             (void**) &resultEnabledState);
                            }
                        }
                    }
                }
                i++;
            }
            // Compute all checks
            status = resHasTypeDef && resInverseRefToParent && resRefToChild && resEnabledState && 1 == nbEnabledState
                         ? SOPC_STATUS_OK
                         : SOPC_STATUS_NOK;
            if (SOPC_STATUS_OK != status)
            {
                printf("<Test_Server_Local_Service: check_references_added_node (Object): Unexpected references:");
                if (!resHasTypeDef)
                {
                    printf(" Bad HasTypeDef reference !");
                }
                if (!resInverseRefToParent)
                {
                    printf(" Bad inverse reference to Parent !");
                }
                if (!resRefToChild)
                {
                    printf(" Bad number of child references. Expected : %d. Results : %d !",
                           NB_OF_CHILD_DIALOG_CONDITION, nbOfRefToChild);
                }
                if (!resEnabledState)
                {
                    printf(
                        " Failed to check subtype effect on EnabledState (Wrong number of references). Expected : "
                        "%d !",
                        NB_OF_REFERENCE_DIALOG_COND_TYPE_ENABLED_STATE);
                }
                if (1 != nbEnabledState)
                {
                    printf(
                        " Failed to check subtype effect on EnabledState (Unicity issue). Results (nbEnabledState): "
                        "%d.",
                        nbEnabledState);
                }
                printf("\n");
            }
        }
        else
        {
            printf("<Test_Server_Local_Service: check_references_added_node: Unexpected number of references\n");
            status = SOPC_STATUS_NOK;
        }
    }
    else
    {
        printf("<Test_Server_Local_Service: check_references_added_node: Unexpected BROWSE result : %s\n",
               SOPC_StatusCodeToString(result->StatusCode));
        status = SOPC_STATUS_NOK;
    }
    // Free memory
    if (NULL != result)
    {
        SOPC_EncodeableObject_Delete(result->encodeableType, (void**) &result);
    }
    return status;
}

static SOPC_ReturnStatus check_inverse_reference_type_to_addedNode(const SOPC_NodeId* type,
                                                                   const SOPC_NodeId* addedNode)
{
    // Browse
    OpcUa_BrowseResult* result = NULL;
    SOPC_ReturnStatus status = SOPC_EncodeableObject_Create(&OpcUa_BrowseResult_EncodeableType, (void**) &result);
    if (SOPC_STATUS_OK == status)
    {
        status = BrowseOneNode(type, result);
        if (SOPC_STATUS_OK != status)
        {
            if (result != NULL)
            {
                SOPC_EncodeableObject_Delete(result->encodeableType, (void**) &result);
            }
            return status;
        }
    }
    else
    {
        printf(
            "<Test_Server_Local_Service: check_inverse_reference_type_to_addedNode: Failed to create BrowseResult "
            "encodeableObject. "
            "status = %d \n",
            status);
    }
    // Check references
    if (SOPC_IsGoodStatus(result->StatusCode))
    {
        // Find and check HasTypeDef (inverse)
        bool resHasTypeDef = FindAndCheckReference(result, false, &HasTypeDefinitionId, addedNode);
        status = resHasTypeDef ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
        // Free memory
        SOPC_EncodeableObject_Delete(result->encodeableType, (void**) &result);
    }
    return status;
}

static SOPC_ReturnStatus configure_custom_build_info(void)
{
    OpcUa_BuildInfo buildInfo;
    OpcUa_BuildInfo_Initialize(&buildInfo);

    SOPC_ReturnStatus status = SOPC_String_InitializeFromCString(&buildInfo.ProductUri, DEFAULT_PRODUCT_URI);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_InitializeFromCString(&buildInfo.ManufacturerName, "Systerel");
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_InitializeFromCString(&buildInfo.ProductName, CUSTOM_BUILD_INFO_PRODUCT_NAME);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_InitializeFromCString(&buildInfo.SoftwareVersion, "1.0.0-test");
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_String_InitializeFromCString(&buildInfo.BuildNumber, "test-custom-build-info");
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetSoftwareBuildInfo(&buildInfo);
    }

    OpcUa_BuildInfo_Clear(&buildInfo);
    return status;
}

static bool check_custom_build_info_applied(void)
{
    const SOPC_NodeId productNameId = SOPC_NODEID_NS0_NUMERIC(OpcUaId_Server_ServerStatus_BuildInfo_ProductName);
    OpcUa_ReadRequest* readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ReturnStatus status = (NULL != readReq) ? SOPC_STATUS_OK : SOPC_STATUS_OUT_OF_MEMORY;
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ReadRequest_SetReadValue(readReq, 0, &productNameId, SOPC_AttributeId_Value, NULL);
    }

    OpcUa_ReadResponse* readResp = NULL;
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_LocalServiceSync(readReq, (void**) &readResp);
    }

    bool ok = SOPC_STATUS_OK == status && SOPC_IsGoodStatus(readResp->ResponseHeader.ServiceResult) &&
              SOPC_IsGoodStatus(readResp->Results[0].Status) &&
              SOPC_VariantArrayType_SingleValue == readResp->Results[0].Value.ArrayType &&
              SOPC_String_Id == readResp->Results[0].Value.BuiltInTypeId &&
              0 == strcmp(CUSTOM_BUILD_INFO_PRODUCT_NAME,
                          SOPC_String_GetRawCString(&readResp->Results[0].Value.Value.String));

    if (NULL != readResp)
    {
        SOPC_EncodeableObject_Delete(readResp->encodeableType, (void**) &readResp);
    }
    return ok;
}

static void check_localServiceRequestMemory(void)
{
    void* response = NULL;
    SOPC_ReturnStatus status = SOPC_STATUS_OK;

    OpcUa_ReadRequest* readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ASSERT(NULL != readReq);
    status = SOPC_ServerHelper_LocalServiceSync(readReq, &response);
    SOPC_ASSERT(SOPC_STATUS_INVALID_STATE == status);
    SOPC_ASSERT(NULL == response);

    readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ASSERT(NULL != readReq);
    status = SOPC_ServerHelper_LocalServiceAsync(readReq, 0);
    SOPC_ASSERT(SOPC_STATUS_INVALID_STATE == status);

    readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ASSERT(NULL != readReq);
    status = SOPC_ServerHelper_LocalServiceAsyncCustom(&SOPC_LocalServiceReadRespCallback, readReq, 0);
    SOPC_ASSERT(SOPC_STATUS_INVALID_STATE == status);

    readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ASSERT(NULL != readReq);
    status = SOPC_ServerHelper_LocalServicePrioAsyncCustom(&SOPC_LocalServiceReadRespCallback, readReq, 0);
    SOPC_ASSERT(SOPC_STATUS_INVALID_STATE == status);

    readReq = SOPC_ReadRequest_Create(1, OpcUa_TimestampsToReturn_Neither);
    SOPC_ASSERT(NULL != readReq);
    status = SOPC_ServerHelper_LocalServiceSync(readReq, NULL);
    SOPC_ASSERT(SOPC_STATUS_INVALID_PARAMETERS == status);

    status = SOPC_ServerHelper_LocalServiceSync(NULL, &response);
    SOPC_ASSERT(SOPC_STATUS_INVALID_PARAMETERS == status);

    printf("<Test_Server_Local_Service: Local service request memory management: OK\n");
}

int main(int argc, char* argv[])
{
    SOPC_UNUSED_ARG(argc);
    SOPC_UNUSED_ARG(argv);

    SOPC_AddressSpace_Node* varNodeCustomDT = SOPC_Calloc(1, sizeof(SOPC_AddressSpace_Node));
    SOPC_ASSERT(NULL != varNodeCustomDT);
    SOPC_AddressSpace_Node* customDefaultBinaryNode = SOPC_Calloc(1, sizeof(SOPC_AddressSpace_Node));
    SOPC_ASSERT(NULL != customDefaultBinaryNode);
    SOPC_AddressSpace_Node* customDTNode = SOPC_Calloc(1, sizeof(SOPC_AddressSpace_Node));
    SOPC_ASSERT(NULL != customDTNode);
    SOPC_AddressSpace_Node* varNodeCustomDT2 = SOPC_Calloc(1, sizeof(SOPC_AddressSpace_Node));
    SOPC_ASSERT(NULL != varNodeCustomDT2);
    SOPC_AddressSpace_Node* custom2DefaultBinaryNode = SOPC_Calloc(1, sizeof(SOPC_AddressSpace_Node));
    SOPC_ASSERT(NULL != custom2DefaultBinaryNode);
    SOPC_AddressSpace_Node* varNodeStructureDT = SOPC_Calloc(1, sizeof(SOPC_AddressSpace_Node));
    SOPC_ASSERT(NULL != varNodeStructureDT);

    SOPC_ReturnStatus status = SOPC_STATUS_OK;
    OpcUa_WriteRequest* pWriteReqSent = NULL;
    OpcUa_WriteRequest* pWriteReqCopy = NULL;

    // Configure log
    SOPC_Log_Configuration logConfiguration = SOPC_Common_GetDefaultLogConfiguration();
    logConfiguration.logSysConfig.fileSystemLogConfig.logDirPath = "./toolkit_test_server_local_service_logs/";
    logConfiguration.logLevel = SOPC_LOG_LEVEL_DEBUG;
    status = SOPC_CommonHelper_Initialize(&logConfiguration, NULL);
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_Initialize();
    }
    if (SOPC_STATUS_OK != status)
    {
        printf("<Test_Server_Local_Service: Failed initializing\n");
    }
    else
    {
        printf("<Test_Server_Local_Service: initialized\n");
    }

    // Test local service request memory management in case of error before server startup
    if (SOPC_STATUS_OK == status)
    {
        check_localServiceRequestMemory();
    }

    const uint32_t sleepTimeout = 50;
    // Loop timeout in milliseconds
    uint32_t loopTimeout = 5000;
    // Counter to stop waiting on timeout
    uint32_t loopCpt = 0;

    // Secu policy configuration
    if (SOPC_STATUS_OK == status)
    {
        SOPC_Endpoint_Config* ep = SOPC_ServerConfigHelper_CreateEndpoint(DEFAULT_ENDPOINT_URL, true);
        SOPC_SecurityPolicy* sp = SOPC_EndpointConfig_AddSecurityConfig(ep, SOPC_SecurityPolicy_Basic256Sha256);

        if (NULL == ep || NULL == sp)
        {
            SOPC_Free(ep);
            status = SOPC_STATUS_OUT_OF_MEMORY;
        }
        else
        {
            status = SOPC_SecurityConfig_SetSecurityModes(sp, SOPC_SecurityModeMask_SignAndEncrypt);
        }

        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_SecurityConfig_AddUserTokenPolicy(sp, &SOPC_UserTokenPolicy_Anonymous);
        }
    }

    // Configure the callback
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetKeyPasswordCallback(&SOPC_TestHelper_AskPass_FromEnv);
    }

    // Server certificates configuration
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetKeyCertPairFromPath("./server_public/server_2k_cert.der",
                                                                "./server_private/encrypted_server_2k_key.pem", true);
    }

    // Set PKI configuration
    if (SOPC_STATUS_OK == status)
    {
        SOPC_PKIProvider* pkiProvider = NULL;
        status = SOPC_PKIProvider_CreateFromStore(SOPC_PKI_PATH, &pkiProvider);
        if (SOPC_STATUS_OK == status)
        {
            status = SOPC_ServerConfigHelper_SetPKIprovider(pkiProvider);
        }
    }
    if (SOPC_STATUS_OK != status)
    {
        printf("<Test_Server_Local_Service: Failed loading certificates and key (check paths are valid)\n");
    }
    else
    {
        printf("<Test_Server_Local_Service: Certificates and key loaded\n");
    }

    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetApplicationDescription(DEFAULT_APPLICATION_URI, DEFAULT_PRODUCT_URI,
                                                                   "S2OPC toolkit server example", NULL,
                                                                   OpcUa_ApplicationType_DiscoveryServer);

        if (SOPC_STATUS_OK != status)
        {
            printf("<Test_Server_Local_Service: Failed setting application description \n");
        }
    }

    // Address space configuration
    SOPC_AddressSpace* address_space = NULL;

#ifdef WITH_EXPAT
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_ConfigureFromXML(NULL, XML_UA_NODESET_PATH, NULL, NULL);
        if (SOPC_STATUS_OK == status)
        {
            address_space = SOPC_ServerConfigHelper_GetAddressSpace();
            status = (NULL != address_space) ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
        }
    }
#else
    if (SOPC_STATUS_OK == status)
    {
        address_space = SOPC_Embedded_AddressSpace_LoadWithAlloc(true);
        status = (NULL != address_space) ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
    }

    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetAddressSpace(address_space);
    }
#endif

    // Add nodes for custom DataType with unknown encoder typechecking
    if (SOPC_STATUS_OK == status)
    {
        status = addNodesForCustomDataTypeTests(address_space, varNodeCustomDT, customDefaultBinaryNode, customDTNode,
                                                varNodeCustomDT2, custom2DefaultBinaryNode, varNodeStructureDT);
    }
    else
    {
        SOPC_Free(varNodeCustomDT);
        SOPC_Free(customDefaultBinaryNode);
        SOPC_Free(customDTNode);
        SOPC_Free(varNodeCustomDT2);
        SOPC_Free(custom2DefaultBinaryNode);
        SOPC_Free(varNodeStructureDT);
    }

    // Configure the default local service asynchronous response callback
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerConfigHelper_SetLocalServiceAsyncResponse(SOPC_LocalServiceDefaultWriteAddRespCallback);
    }

    // Configure a custom build info (non-regression test, see configure_custom_build_info)
    if (SOPC_STATUS_OK == status)
    {
        status = configure_custom_build_info();
        if (SOPC_STATUS_OK != status)
        {
            printf("<Test_Server_Local_Service: Failed setting custom build info \n");
        }
    }

    // Asynchronous request to start server
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_ServerHelper_StartServer(SOPC_ServerStoppedCallback);
    }

    /*
     * LOCAL SERVICE: GetEndpoints
     */

    /* Synchronous request to get endpoints */
    if (SOPC_STATUS_OK == status)
    {
        printf("<Test_Server_Local_Service: Server started\n");

        // Use 1 as getEndpoints request context
        OpcUa_GetEndpointsResponse* resp = NULL;
        status =
            SOPC_ServerHelper_LocalServiceSync(SOPC_GetEndpointsRequest_Create(DEFAULT_ENDPOINT_URL), (void**) &resp);

        if (SOPC_STATUS_OK == status)
        {
            bool res = checkGetEndpointsResponse(resp);
            status = (res ? SOPC_STATUS_OK : SOPC_STATUS_NOK);
        }

        if (SOPC_STATUS_OK == status)
        {
            printf("<Test_Server_Local_Service: Get endpoints local service synchronous call: OK\n");
        }
        else
        {
            printf("<Test_Server_Local_Service: Get endpoints local  service synchronous call: NOK\n");
        }
    }

    // Check the custom build info configured before starting the server was effectively used
    // (see configure_custom_build_info): confirms SOPC_HelperInternal_OpenEndpoints took the
    // custom build info branch, not the default one.
    if (SOPC_STATUS_OK == status)
    {
        status = check_custom_build_info_applied() ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
        printf("<Test_Server_Local_Service: Custom build info applied to ServerStatus.BuildInfo: %s\n",
               SOPC_STATUS_OK == status ? "OK" : "NOK");
    }

    if (SOPC_STATUS_OK == status)
    {
        OpcUa_RegisterServer2Response* resp = NULL;
        status = SOPC_ServerHelper_LocalServiceSync(SOPC_RegisterServer2Request_CreateFromServerConfiguration(),
                                                    (void**) &resp);

        if (SOPC_STATUS_OK == status && 0 == (resp->ResponseHeader.ServiceResult & SOPC_GoodStatusOppositeMask))
        {
            status = resp->NoOfConfigurationResults > 0 ? SOPC_STATUS_OK : SOPC_STATUS_NOK;
            for (int32_t i = 0; SOPC_STATUS_OK == status && i < resp->NoOfConfigurationResults; i++)
            {
                if (0 != (resp->ConfigurationResults[i] & SOPC_GoodStatusOppositeMask))
                {
                    // Status is not good, configuration failed
                    status = SOPC_STATUS_NOK;
                }
            }
        }
        else
        {
            status = SOPC_STATUS_NOK;
        }

        OpcUa_RegisterServer2Response_Clear(resp);
        SOPC_Free(resp);

        if (SOPC_STATUS_OK == status)
        {
            printf("<Test_Server_Local_Service: RegisterServer2 local service synchronous call: OK\n");
        }
        else
        {
            printf("<Test_Server_Local_Service: RegisterServer2 local  service synchronous call: NOK\n");
        }
    }

    if (SOPC_STATUS_OK == status)
    {
        status = test_local_discovery_records();
        printf("<Test_Server_Local_Service: discovery records through local services: %s\n",
               SOPC_STATUS_OK == status ? "OK" : "NOK");
    }

    /*
     * LOCAL SERVICE: Read initial node attributes values
     */

    if (SOPC_STATUS_OK == status)
    {
        /* Create a service request message and send it through session (read service)*/
        // msg freed when sent
        // Use 1 as read request context
        status =
            SOPC_ServerHelper_LocalServiceAsyncCustom(&SOPC_LocalServiceReadRespCallback, getReadRequest_message(), 1);
        if (SOPC_STATUS_OK == status)
        {
            printf("<Test_Server_Local_Service: local read asynchronous request: OK\n");
        }
        else
        {
            printf("<Test_Server_Local_Service: local read asynchronous request: NOK\n");
        }
    }

    /* Wait until service response is received */
    loopCpt = 0;
    while (SOPC_STATUS_OK == status && test_results_get_service_result() == false &&
           loopCpt * sleepTimeout <= loopTimeout)
    {
        loopCpt++;
        SOPC_Sleep(sleepTimeout);
    }

    /*
     * LOCAL SERVICE: Write node values
     */

    if (SOPC_STATUS_OK == status)
    {
        // Reset expected result
        test_results_set_service_result(false);

        // Create WriteRequest to be sent (deallocated by toolkit) */
        pWriteReqSent = tlibw_new_WriteRequest(address_space);

        // Create same WriteRequest to check results on response reception */
        pWriteReqCopy = tlibw_new_WriteRequest(address_space);
        test_results_set_WriteRequest(pWriteReqCopy);

        // Use 1 as write request context
        status = SOPC_ServerHelper_LocalServiceAsync(pWriteReqSent, 1);
        if (SOPC_STATUS_OK == status)
        {
            printf("<Test_Server_Local_Service: local write asynchronous request: OK\n");
        }
        else
        {
            printf("<Test_Server_Local_Service: local write asynchronous request: NOK\n");
        }
    }

    /* Wait until service response is received */
    loopCpt = 0;
    while (SOPC_STATUS_OK == status && test_results_get_service_result() == false &&
           loopCpt * sleepTimeout <= loopTimeout)
    {
        loopCpt++;
        SOPC_Sleep(sleepTimeout);
    }

    if (loopCpt * sleepTimeout > loopTimeout)
    {
        status = SOPC_STATUS_TIMEOUT;
    }

    /*
     * LOCAL SERVICE: Read node values that were written and check values are modified as requested
     */

    if (SOPC_STATUS_OK == status)
    {
        // Reset expected result
        test_results_set_service_result(false);
        /* Sends another ReadRequest, to verify that the AddS has changed */
        /* The callback will call the verification */
        // msg freed when sent
        // Use 2 as read request context
        status = SOPC_ServerHelper_LocalServiceAsyncCustom(&SOPC_LocalServiceReadRespCallback,
                                                           getReadRequest_verif_message(), 2);
        if (SOPC_STATUS_OK == status)
        {
            printf("<Test_Server_Local_Service: local read asynchronous request: OK\n");
        }
        else
        {
            printf("<Test_Server_Local_Service: local read asynchronous request: NOK\n");
        }
    }

    /* Wait until service response is received */
    loopCpt = 0;
    while (SOPC_STATUS_OK == status && test_results_get_service_result() == false &&
           loopCpt * sleepTimeout <= loopTimeout)
    {
        loopCpt++;
        SOPC_Sleep(sleepTimeout);
    }

    if (loopCpt * sleepTimeout > loopTimeout)
    {
        status = SOPC_STATUS_TIMEOUT;
    }

    /* Now the request can be freed */
    test_results_set_WriteRequest(NULL);
    SOPC_EncodeableObject_Delete(&OpcUa_WriteRequest_EncodeableType, (void**) &pWriteReqCopy);

    // Test write of value with known DataType NodeId but unknown encoder
    if (SOPC_STATUS_OK == status)
    {
        status = check_writeCustomDataType(address_space, varNodeCustomDT, varNodeCustomDT2, varNodeStructureDT);
    }

    // Check read of DataType node DataTypeDefinition attribute
    if (SOPC_STATUS_OK == status)
    {
        status = check_readDataTypeDefinition(address_space);
    }

    // Non regression test on concurrent read / write
    test_concurrent_write_read_non_reg();

    /*
     * LOCAL SERVICE: AddNodeObject (recursive) & AddNodeMethod
     */

    if (SOPC_STATUS_OK == status)
    {
        // Reset expected result
        test_results_set_service_result(false);

        /* Create AddNodeRequest to be sent (deallocated by toolkit) */
        OpcUa_AddNodesRequest* addNodesReq = SOPC_AddNodesRequest_Create(2);

        /* Create params for Object to add */
        // 1) parent
        SOPC_ExpandedNodeId parentNode;
        SOPC_ExpandedNodeId_Initialize(&parentNode);
        parentNode.NodeId = ObjectsFolder;
        // 2) ref type from parent to the node to add : OrganizeTypeId
        // 3) Node to add (nodeId etc)
        SOPC_ExpandedNodeId nodeToAdd;
        SOPC_ExpandedNodeId_Initialize(&nodeToAdd);
        nodeToAdd.NodeId = newObjNodeId;
        // 4) BrowseName of the node to add
        SOPC_QualifiedName nodeToAddBrowseName;
        SOPC_QualifiedName_Initialize(&nodeToAddBrowseName);
        nodeToAddBrowseName.NamespaceIndex = 1;
        status = SOPC_String_AttachFromCstring(&nodeToAddBrowseName.Name, "NewAddedNode");
        // 5) Type def of the node to add
        SOPC_ExpandedNodeId typeDefinition;
        SOPC_ExpandedNodeId_Initialize(&typeDefinition);
        typeDefinition.NodeId = DialogConditionType;

        status = SOPC_AddNodeRequest_SetObjectAttributes(addNodesReq, 0, &parentNode, &OrganizeTypeId, &nodeToAdd,
                                                         &nodeToAddBrowseName, &typeDefinition, NULL, NULL, NULL, NULL,
                                                         NULL);

        /* Adapt params for Method to add */
        // 2) ref type from parent to the node to add : HasComponentTypeId
        // 3) Node to add (nodeId etc)
        SOPC_ExpandedNodeId_Initialize(&nodeToAdd);
        nodeToAdd.NodeId = newMetNodeId;
        // 4) BrowseName of the node to add
        SOPC_QualifiedName_Initialize(&nodeToAddBrowseName);
        nodeToAddBrowseName.NamespaceIndex = 1;
        status = SOPC_String_AttachFromCstring(&nodeToAddBrowseName.Name, "NewMetAddedNode");

        status = SOPC_AddNodeRequest_SetMethodAttributes(addNodesReq, 1, &parentNode, &HasComponentTypeId, &nodeToAdd,
                                                         &nodeToAddBrowseName, NULL, NULL, NULL, NULL, NULL, NULL);

        // Use 1 as AddNode request context
        status = SOPC_ServerHelper_LocalServiceAsync(addNodesReq, 1);
        if (SOPC_STATUS_OK == status)
        {
            printf("<Test_Server_Local_Service: local addNode asynchronous request: OK\n");
        }
        else
        {
            printf("<Test_Server_Local_Service: local addNode asynchronous request: NOK\n");
        }

        /* Wait until service response is received */
        loopCpt = 0;
        while (SOPC_STATUS_OK == status && test_results_get_service_result() == false &&
               loopCpt * sleepTimeout <= loopTimeout)
        {
            loopCpt++;
            SOPC_Sleep(sleepTimeout);
        }

        if (loopCpt * sleepTimeout > loopTimeout)
        {
            status = SOPC_STATUS_TIMEOUT;
        }

        /* Check the references of the Object node added*/
        if (SOPC_STATUS_OK == status)
        {
            status = check_references_added_node(&newObjNodeId, &OrganizeTypeId);
            printf("<Test_Server_Local_Service: check_references_added_node (Object): %s\n",
                   SOPC_STATUS_OK == status ? "OK" : "NOK");
        }
        /* Check the references of the Method node added */
        if (SOPC_STATUS_OK == status)
        {
            status = check_references_added_node(&newMetNodeId, &HasComponentTypeId);
            printf("<Test_Server_Local_Service: check_references_added_node (Method): %s\n",
                   SOPC_STATUS_OK == status ? "OK" : "NOK");
        }
        /* Check the inverse references of the Object node added (DialogConditionType->newObjNodeId) */
        if (SOPC_STATUS_OK == status)
        {
            status = check_inverse_reference_type_to_addedNode(&DialogConditionType, &newObjNodeId);
            printf("<Test_Server_Local_Service: check_inverse_reference_type_to_addedNode (Object): %s\n",
                   SOPC_STATUS_OK == status ? "OK" : "NOK");
        }
    }

    // Asynchronous request to stop the server
    SOPC_ReturnStatus stopStatus = SOPC_ServerHelper_StopServer();

    // Clear the toolkit configuration and stop toolkit threads
    bool areNodeReleased = SOPC_AddressSpace_AreNodesReleasable(address_space);
    SOPC_ServerConfigHelper_Clear();
    if (!areNodeReleased)
    {
        // Node variant content was cleared but allocated nodes still need to be released
        SOPC_AddressSpace_Node_Clear(address_space, varNodeCustomDT);
        SOPC_Free(varNodeCustomDT);
        SOPC_AddressSpace_Node_Clear(address_space, customDefaultBinaryNode);
        SOPC_Free(customDefaultBinaryNode);
        SOPC_AddressSpace_Node_Clear(address_space, customDTNode);
        SOPC_Free(customDTNode);
        SOPC_AddressSpace_Node_Clear(address_space, varNodeCustomDT2);
        SOPC_Free(varNodeCustomDT2);
        SOPC_AddressSpace_Node_Clear(address_space, custom2DefaultBinaryNode);
        SOPC_Free(custom2DefaultBinaryNode);
        SOPC_AddressSpace_Node_Clear(address_space, varNodeStructureDT);
        SOPC_Free(varNodeStructureDT);
    }
    SOPC_CommonHelper_Clear();

    if (SOPC_STATUS_OK == status && SOPC_STATUS_OK == stopStatus)
    {
        printf("<Test_Server_Local_Service: final result: OK\n");
    }
    else
    {
        printf("<Test_Server_Local_Service: final result NOK with status = '%d' and stopStatus = '%d'\n", status,
               stopStatus);
    }

    return (SOPC_STATUS_OK == status && SOPC_STATUS_OK == stopStatus) ? 0 : 1;
}
