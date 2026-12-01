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
 * \brief Unit tests for SOPC_Event_GetNbVariables and SOPC_Event_ForEachVar consistency,
 *        and for the AlarmConditionType event instances (unique EventId, concurrent creation).
 */

#include "check_helpers.h"

#include <check.h>

#include "sopc_event.h"
#include "sopc_macros.h"
#include "sopc_threads.h"
#include "sopc_types.h"

#define NB_CONCURRENT_THREADS 4
#define NB_INSTANCES_PER_THREAD 20

typedef struct
{
    size_t count;
} EventVarCountCtx;

static void count_event_var_cb(const char* qnPath,
                               SOPC_Variant* var,
                               const SOPC_NodeId* dataType,
                               int32_t valueRank,
                               uintptr_t user_data)
{
    SOPC_UNUSED_ARG(qnPath);
    SOPC_UNUSED_ARG(var);
    SOPC_UNUSED_ARG(dataType);
    SOPC_UNUSED_ARG(valueRank);

    EventVarCountCtx* ctx = (EventVarCountCtx*) user_data;
    ctx->count += 1;
}

START_TEST(test_get_nb_variables_matches_foreach_on_alarm_template)
{
    SOPC_Event* alarmEvent = SOPC_Event_GetInstanceAlarmConditionType();
    EventVarCountCtx ctx = {0};

    ck_assert(NULL != alarmEvent);
    ck_assert(0 < SOPC_Event_GetNbVariables(alarmEvent));
    SOPC_Event_ForEachVar(alarmEvent, &count_event_var_cb, (uintptr_t) &ctx);
    ck_assert_uint_eq(SOPC_Event_GetNbVariables(alarmEvent), ctx.count);
    SOPC_Event_Delete(&alarmEvent);
}
END_TEST

START_TEST(test_create_copy_preserves_nb_variables)
{
    SOPC_Event* alarmEvent = SOPC_Event_GetInstanceAlarmConditionType();
    SOPC_Event* alarmEventCopy = NULL;
    EventVarCountCtx ctx = {0};

    ck_assert(NULL != alarmEvent);
    alarmEventCopy = SOPC_Event_CreateCopy(alarmEvent, false);
    ck_assert(NULL != alarmEventCopy);
    ck_assert_uint_eq(SOPC_Event_GetNbVariables(alarmEvent), SOPC_Event_GetNbVariables(alarmEventCopy));
    SOPC_Event_ForEachVar(alarmEventCopy, &count_event_var_cb, (uintptr_t) &ctx);
    ck_assert_uint_eq(SOPC_Event_GetNbVariables(alarmEventCopy), ctx.count);
    SOPC_Event_Delete(&alarmEventCopy);
    SOPC_Event_Delete(&alarmEvent);
}
END_TEST

/* Returns true if the LocalTime field of the event is a valid TimeZoneDataType with default values,
 * and if it can be set */
static bool check_alarm_instance_local_time(SOPC_Event* alarmEvent)
{
    const SOPC_Variant* var = SOPC_Event_GetVariableFromStrPath(alarmEvent, "0:LocalTime");
    bool valid = (NULL != var && SOPC_ExtensionObject_Id == var->BuiltInTypeId &&
                  SOPC_VariantArrayType_SingleValue == var->ArrayType && NULL != var->Value.ExtObject);
    const SOPC_ExtensionObject* extObj = valid ? var->Value.ExtObject : NULL;
    valid = valid && SOPC_ExtObjBodyEncoding_Object == extObj->Encoding &&
            &OpcUa_TimeZoneDataType_EncodeableType == extObj->Body.Object.ObjType &&
            NULL != extObj->Body.Object.Value &&
            &OpcUa_TimeZoneDataType_EncodeableType ==
                ((const OpcUa_TimeZoneDataType*) extObj->Body.Object.Value)->encodeableType;
    const OpcUa_TimeZoneDataType* storedLocalTime =
        valid ? (const OpcUa_TimeZoneDataType*) extObj->Body.Object.Value : NULL;
    valid = valid && 0 == storedLocalTime->Offset && !storedLocalTime->DaylightSavingInOffset;

    OpcUa_TimeZoneDataType localTime;
    OpcUa_TimeZoneDataType_Initialize(&localTime);
    localTime.Offset = 60;
    localTime.DaylightSavingInOffset = true;
    valid = valid && SOPC_STATUS_OK == SOPC_Event_SetLocalTime(alarmEvent, &localTime);
    // SetLocalTime replaces the content in place, so the variant still references the same object
    valid = valid && 60 == storedLocalTime->Offset && storedLocalTime->DaylightSavingInOffset;
    OpcUa_TimeZoneDataType_Clear(&localTime);
    return valid;
}

static void* create_alarm_instances_thread_fct(void* arg)
{
    size_t* nbFailures = (size_t*) arg;
    for (size_t i = 0; i < NB_INSTANCES_PER_THREAD; i++)
    {
        SOPC_Event* alarmEvent = SOPC_Event_GetInstanceAlarmConditionType();
        const SOPC_ByteString* eventId = (NULL != alarmEvent ? SOPC_Event_GetEventId(alarmEvent) : NULL);
        if (NULL == eventId || 0 >= eventId->Length || !check_alarm_instance_local_time(alarmEvent))
        {
            *nbFailures += 1;
        }
        SOPC_Event_Delete(&alarmEvent);
    }
    return NULL;
}

/* Several threads create AlarmConditionType instances without synchronization between them
 * (as the A&C client does from the application thread and from a user thread creating an alarms group).
 * Run under ThreadSanitizer to detect a data race on the shared event templates. */
START_TEST(test_alarm_instances_created_concurrently)
{
    SOPC_Thread threads[NB_CONCURRENT_THREADS];
    size_t nbFailures[NB_CONCURRENT_THREADS] = {0};

    for (size_t i = 0; i < NB_CONCURRENT_THREADS; i++)
    {
        ck_assert_int_eq(SOPC_STATUS_OK, SOPC_Thread_Create(&threads[i], &create_alarm_instances_thread_fct,
                                                            &nbFailures[i], "alarm_instances"));
    }
    for (size_t i = 0; i < NB_CONCURRENT_THREADS; i++)
    {
        ck_assert_int_eq(SOPC_STATUS_OK, SOPC_Thread_Join(&threads[i]));
        ck_assert_uint_eq(0, nbFailures[i]);
    }
}
END_TEST

START_TEST(test_alarm_instances_have_unique_event_id)
{
    SOPC_Event* alarmEvent1 = SOPC_Event_GetInstanceAlarmConditionType();
    SOPC_Event* alarmEvent2 = SOPC_Event_GetInstanceAlarmConditionType();
    ck_assert(NULL != alarmEvent1);
    ck_assert(NULL != alarmEvent2);

    const SOPC_ByteString* eventId1 = SOPC_Event_GetEventId(alarmEvent1);
    const SOPC_ByteString* eventId2 = SOPC_Event_GetEventId(alarmEvent2);
    ck_assert(NULL != eventId1);
    ck_assert(NULL != eventId2);
    ck_assert_int_gt(eventId1->Length, 0);
    ck_assert_int_gt(eventId2->Length, 0);
    ck_assert(!SOPC_ByteString_Equal(eventId1, eventId2));

    SOPC_Event_Delete(&alarmEvent1);
    SOPC_Event_Delete(&alarmEvent2);
}
END_TEST

Suite* tests_make_suite_event_variables(void)
{
    Suite* s = suite_create("EventVariables");
    TCase* tc = tcase_create("EventVariables");

    tcase_add_test(tc, test_get_nb_variables_matches_foreach_on_alarm_template);
    tcase_add_test(tc, test_create_copy_preserves_nb_variables);
    tcase_add_test(tc, test_alarm_instances_created_concurrently);
    tcase_add_test(tc, test_alarm_instances_have_unique_event_id);
    suite_add_tcase(s, tc);

    return s;
}
