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

#include "check_helpers.h"

#include <check.h>
#include <inttypes.h>
#include <math.h>

#include "request_handle_bs.h"
#include "sopc_event_timer_manager.h"
#include "sopc_toolkit_config_constants.h"
#include "subscription_core_bs.h"
#include "user_authentication_bs.h"

#include "sopc_mem_alloc.h"
#include "sopc_types.h"

START_TEST(test_request_handle_bs)
{
    constants__t_client_request_handle_i req_handle = 0;

    // Use all request handles available && check values are correctly set
    for (uint32_t i = 1; i <= SOPC_MAX_PENDING_REQUESTS; i++)
    {
        request_handle_bs__client_fresh_req_handle(constants__e_msg_session_create_req,
                                                   constants__e_msg_session_create_resp, false, (uintptr_t) i,
                                                   &req_handle);
        ck_assert_int_eq(i, req_handle); // request handle matches index (implem dependent)

        // check associated context
        constants__t_msg_type_i msg_type = constants__c_msg_type_indet;
        request_handle_bs__get_req_handle_req_typ(req_handle, &msg_type);
        ck_assert_int_eq(constants__e_msg_session_create_req, msg_type);
        request_handle_bs__get_req_handle_resp_typ(req_handle, &msg_type);
        ck_assert_int_eq(constants__e_msg_session_create_resp, msg_type);
        bool is_app = true;
        constants__t_application_context_i app_context = 0;
        request_handle_bs__get_req_handle_app_context(req_handle, &is_app, &app_context);
        ck_assert_int_eq(false, is_app);
        ck_assert_int_eq(i, (uint32_t) app_context);

        // check channel association
        request_handle_bs__set_req_handle_channel(req_handle, i);
        constants__t_channel_i channel = constants_bs__c_channel_indet;
        request_handle_bs__get_req_handle_channel(req_handle, &channel);
        ck_assert_int_eq(i, channel);

        // check validate function
        bool is_valid = false;
        request_handle_bs__is_valid_req_handle(req_handle, &is_valid);
        ck_assert_int_eq(true, is_valid);
        is_valid = false;
        request_handle_bs__client_validate_response_request_handle(i, i, constants__e_msg_session_create_resp,
                                                                   &is_valid);
        ck_assert_int_eq(true, is_valid);

        /* Test an invalid channel with valid request handle */
        request_handle_bs__client_validate_response_request_handle(i + 1, i, constants__e_msg_session_create_resp,
                                                                   &is_valid);
        ck_assert_int_eq(false, is_valid);

        /* Test an invalid request handle with valid channel */
        is_valid = true;
        request_handle_bs__client_validate_response_request_handle(i, i + 1, constants__e_msg_session_create_resp,
                                                                   &is_valid);
        ck_assert_int_eq(false, is_valid);

        /* Test an valid request handle with valid channel but invalid response message type */
        is_valid = true;
        request_handle_bs__client_validate_response_request_handle(i, i, constants__e_msg_session_activate_resp,
                                                                   &is_valid);
        ck_assert_int_eq(false, is_valid);
    }

    // Check there is no more available
    req_handle = 1; // init non indet value
    ck_assert_int_ne(constants__c_client_request_handle_indet, req_handle);
    request_handle_bs__client_fresh_req_handle(constants__e_msg_session_create_req,
                                               constants__e_msg_session_create_resp, false, (uintptr_t) NULL,
                                               &req_handle);
    ck_assert_int_eq(constants__c_client_request_handle_indet, req_handle);

    // Remove non contiguous request handles
    uint32_t remove_req_handles[] = {10, 2, 50, 1};

    // Remove the first 2
    request_handle_bs__client_remove_req_handle(remove_req_handles[0]);
    request_handle_bs__client_remove_req_handle(remove_req_handles[1]);

    request_handle_bs__client_fresh_req_handle(constants__e_msg_session_create_req,
                                               constants__e_msg_session_create_resp, false, 0, &req_handle);
    // request handle matches expected (implem dependent):
    //  due to circular behavior 2 is first after SOPC_MAX_PENDING_REQUESTS
    ck_assert_int_eq(2, req_handle);

    request_handle_bs__client_fresh_req_handle(constants__e_msg_session_create_req,
                                               constants__e_msg_session_create_resp, false, 0, &req_handle);
    ck_assert_int_eq(10, req_handle); // request handle matches expected (implem dependent)

    // Remove the last 2
    request_handle_bs__client_remove_req_handle(remove_req_handles[2]);
    request_handle_bs__client_remove_req_handle(remove_req_handles[3]);

    request_handle_bs__client_fresh_req_handle(constants__e_msg_session_create_req,
                                               constants__e_msg_session_create_resp, false, 0, &req_handle);
    // request handle matches expected (implem dependent):
    //  due to circular behavior 50 is first after 10
    ck_assert_int_eq(50, req_handle);
    request_handle_bs__client_fresh_req_handle(constants__e_msg_session_create_req,
                                               constants__e_msg_session_create_resp, false, 0, &req_handle);
    ck_assert_int_eq(1, req_handle); // request handle matches expected (implem dependent)
}
END_TEST

START_TEST(test_subscription_revised_publish_interval)
{
    const double res = SOPC_TIMER_RESOLUTION_MS;
    const double min = SOPC_MIN_SUBSCRIPTION_INTERVAL_DURATION;
    const double max = SOPC_MAX_SUBSCRIPTION_INTERVAL_DURATION;
    // Requested publish interval and expected revised value (nearest multiple of resolution in [min, max])
    const double cases[][2] = {
        {min, min},                     // multiple kept
        {min + 3 * res, min + 3 * res}, // multiple kept
        {min + 0.5 * res - 0.5, min},   // just below tie (fractional if res > 1), round down
        {min + 0.4 * res, min},         // round down
        {min + 0.6 * res, min + res},   // round up
        {min + 0.5 * res, min + res},   // tie: upper multiple
        {max - 0.4 * res, max},         // round up
        {max, max},                     // multiple kept
        {max + 1, max},                 // above max
        {min - 1, min},                 // below min
        {0, min},                       // zero
        {-1, min},                      // negative
        {NAN, min},                     // NaN
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        constants__t_opcua_duration_i revisedPublishInterval = 0;
        t_entier4 revisedLifetimeCount = 0;
        t_entier4 revisedMaxKeepAlive = 0;
        t_entier4 revisedMaxNotificationsPerPublish = 0;
        subscription_core_bs__compute_create_subscription_revised_params(
            cases[i][0], 30, 10, 0, &revisedPublishInterval, &revisedLifetimeCount, &revisedMaxKeepAlive,
            &revisedMaxNotificationsPerPublish);
        ck_assert_double_eq(cases[i][1], revisedPublishInterval);
    }
}
END_TEST

static SOPC_ExtensionObject* create_user_token(SOPC_EncodeableType* tokenType, void** ppToken)
{
    SOPC_ExtensionObject* extObj = SOPC_Calloc(1, sizeof(SOPC_ExtensionObject));
    ck_assert_ptr_nonnull(extObj);
    SOPC_ExtensionObject_Initialize(extObj);
    *ppToken = NULL;
    SOPC_ReturnStatus status = SOPC_ExtensionObject_CreateObject(extObj, tokenType, ppToken);
    ck_assert_int_eq(SOPC_STATUS_OK, status);
    return extObj;
}

static void delete_user_token(SOPC_ExtensionObject* extObj)
{
    SOPC_ExtensionObject_Clear(extObj);
    SOPC_Free(extObj);
}

static void check_shallow_copy(constants__t_user_token_type_i tokenType,
                               SOPC_ExtensionObject* userToken,
                               bool expectedValid)
{
    t_bool valid = !expectedValid;
    constants__t_user_token_i copy = NULL;
    user_authentication_bs__shallow_copy_user_token(tokenType, userToken, &valid, &copy);
    ck_assert(expectedValid == valid);
    if (expectedValid)
    {
        ck_assert_ptr_nonnull(copy);
        ck_assert_ptr_eq(userToken->Body.Object.ObjType, copy->Body.Object.ObjType);
        delete_user_token(copy);
    }
    else
    {
        ck_assert_ptr_null(copy);
    }
}

START_TEST(test_user_authentication_shallow_copy_user_token)
{
    SOPC_ByteString data;
    SOPC_ByteString_Initialize(&data);
    const SOPC_Byte dataBytes[] = {0xDE, 0xAD, 0xBE, 0xEF};
    ck_assert_int_eq(SOPC_STATUS_OK, SOPC_ByteString_CopyFromBytes(&data, dataBytes, (int32_t) sizeof(dataBytes)));

    /* Anonymous */
    void* token = NULL;
    SOPC_ExtensionObject* userToken = create_user_token(&OpcUa_AnonymousIdentityToken_EncodeableType, &token);
    OpcUa_AnonymousIdentityToken* anon = token;
    ck_assert_int_eq(SOPC_STATUS_OK, SOPC_String_CopyFromCString(&anon->PolicyId, "anonymous"));
    check_shallow_copy(constants__e_userTokenType_anonymous, userToken, true);
    delete_user_token(userToken);

    /* X509 */
    userToken = create_user_token(&OpcUa_X509IdentityToken_EncodeableType, &token);
    OpcUa_X509IdentityToken* x509 = token;
    ck_assert_int_eq(SOPC_STATUS_OK, SOPC_String_CopyFromCString(&x509->PolicyId, "x509"));
    ck_assert_int_eq(SOPC_STATUS_OK, SOPC_ByteString_Copy(&x509->CertificateData, &data));
    check_shallow_copy(constants__e_userTokenType_x509, userToken, true);
    delete_user_token(userToken);

    /* Issued: not supported, must be rejected without crash */
    userToken = create_user_token(&OpcUa_IssuedIdentityToken_EncodeableType, &token);
    OpcUa_IssuedIdentityToken* issued = token;
    ck_assert_int_eq(SOPC_STATUS_OK, SOPC_String_CopyFromCString(&issued->PolicyId, "issued"));
    ck_assert_int_eq(SOPC_STATUS_OK, SOPC_ByteString_Copy(&issued->TokenData, &data));
    check_shallow_copy(constants__e_userTokenType_issued, userToken, false);
    delete_user_token(userToken);

    SOPC_ByteString_Clear(&data);
}
END_TEST

Suite* tests_make_suite_B_base_machines(void)
{
    Suite* s;
    TCase* tc_request_handle;
    TCase* tc_subscription;
    TCase* tc_user_authentication;

    s = suite_create("B base machine tests");
    tc_request_handle = tcase_create("Request handle");
    tc_subscription = tcase_create("Subscription revised parameters");
    tc_user_authentication = tcase_create("User authentication");

    tcase_add_test(tc_request_handle, test_request_handle_bs);
    suite_add_tcase(s, tc_request_handle);
    tcase_add_test(tc_subscription, test_subscription_revised_publish_interval);
    suite_add_tcase(s, tc_subscription);
    tcase_add_test(tc_user_authentication, test_user_authentication_shallow_copy_user_token);
    suite_add_tcase(s, tc_user_authentication);

    return s;
}
