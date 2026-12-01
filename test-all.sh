#!/bin/bash

# Licensed to Systerel under one or more contributor license
# agreements. See the NOTICE file distributed with this work
# for additional information regarding copyright ownership.
# Systerel licenses this file to you under the Apache
# License, Version 2.0 (the "License"); you may not use this
# file except in compliance with the License. You may obtain
# a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing,
# software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
# KIND, either express or implied.  See the License for the
# specific language governing permissions and limitations
# under the License.


#  Check toolkit tests binaries are present and run them.
#
#  Each ctest test is capped at S2OPC_CTEST_TIMEOUT seconds (default 500).

S2OPC_CTEST_TIMEOUT="${S2OPC_CTEST_TIMEOUT:-500}"

run_ctest_suite() {
    local suite_label="$1"
    shift

    echo "=== Running ctest suite: ${suite_label} (per-test timeout=${S2OPC_CTEST_TIMEOUT}s) ==="
    ctest --output-on-failure -T test --no-compress-output \
        --test-output-size-passed 65536 --test-output-size-failed 65536 \
        --timeout "${S2OPC_CTEST_TIMEOUT}" "$@"
}

MY_DIR="$(cd "$(dirname "$0")" && pwd)"
BIN_DIR="${MY_DIR}/bin"
BUILD_DIR="${MY_DIR}/build"
PYS2OPC_LIB_IS_PRESENT=$(ls ${BUILD_DIR}/lib/pys2opc*.whl 2> /dev/null | wc -l)
CLIENTSERVER_TEST_DIR=${BUILD_DIR}/tests/ClientServer
CLIENTSERVER_SAMPLE_DIR=${BUILD_DIR}/samples/ClientServer
CLIENTSERVER_CTEST_FILE="${CLIENTSERVER_TEST_DIR}/CTestTestfile.cmake"
CLIENTSERVER_SAMPLE_CTEST_FILE="${CLIENTSERVER_SAMPLE_DIR}/CTestTestfile.cmake"
PUBSUB_TEST_DIR=${BUILD_DIR}/tests/PubSub
PUBSUB_CTEST_FILE="${PUBSUB_TEST_DIR}/CTestTestfile.cmake"
TAP_DIR="${BUILD_DIR}/bin"

PUSH_SERVER_TAP_FILES='push_server_csr_invalid.tap
push_server_csr_valid_newKey.tap
push_server_csr_valid_noNewKey.tap
push_server_revoke.tap
push_server_self_signed.tap
push_server_trusted_int.tap
push_server_untrusted.tap'

CLIENTSERVER_TAP_FILES='check_helpers.tap
check_looper_thread_prio_affinity.tap
ask_password.tap
check_security_policy_config.tap
check_sc_rcv_buffer.tap
check_sc_rcv_encrypted_buffer.tap
check_sc_client_reverse.tap
check_sc_server_reverse.tap
check_sks.tap
check_sockets.tap
check_wrapper.tap
client_RHE_faults_test.tap
check_file_transfer.tap
client_server_test.tap
client_server_test_add_nodes.tap
client_server_test_delete_nodes.tap
client_service_faults_test.tap
client_sub_lifetime_test.tap
sc_establish_timeout.tap
sc_renew.tap
secure_channel_level_None.tap
secure_channel_level_SignAndEncrypt_B256Sha256_2048bit.tap
secure_channel_level_SignAndEncrypt_B256Sha256_2048bit_server_vs_4096bit_client.tap
secure_channel_level_SignAndEncrypt_B256Sha256_4096bit.tap
secure_channel_level_SignAndEncrypt_B256Sha256_4096bit_server_vs_2048bit_client.tap
secure_channel_level_Sign_B256Sha256_2048bit.tap
secure_channel_level_Sign_B256_2048bit.tap
session_timeout.tap
toolkit_test_client_conn_lifetime.tap
toolkit_test_discovery_register_server2.tap
toolkit_test_file_transfer.tap
toolkit_test_server_client.tap
toolkit_test_server_client_busy.tap
toolkit_test_server_client_expired_cert.tap
toolkit_test_server_diagnostics_enabled_flag.tap
toolkit_test_server_diagnostics_inhibited.tap
toolkit_test_server_local_busy.tap
toolkit_test_server_local_service.tap
toolkit_test_server_local_service_prio.tap
toolkit_test_server_notif_session_events.tap
toolkit_test_server_restart.tap
toolkit_test_server_write_behavior_cb.tap
toolkit_test_suite_client.tap
validation.tap
s2opc_write.tap
s2opc_write_X509.tap
s2opc_wrapper_write.tap
s2opc_read.tap
s2opc_read_X509.tap
s2opc_wrapper_read.tap
s2opc_browse.tap
s2opc_wrapper_browse.tap
s2opc_discovery.tap
s2opc_wrapper_get_endpoints.tap
s2opc_wrapper_subscribe.tap
'${PUSH_SERVER_TAP_FILES}''

PUBSUB_TAP_FILES='interop_pub_test.tap
interop_sub_test.tap
interop_pub_encrypted_interop.tap
ll_multi_pub_sub_test.tap
ll_pub_sub_conf_test.tap
ll_pub_sub_test.tap
ll_pub_sub_xml_test.tap
mqtt_pubsub_test.tap
pubsub_scheduler_udp.tap
pubsub_sign_failure_callback.tap
pubsub_sched_ethernet.tap
pubsub_sched_ethernet_with_recv_itf.tap
pubsub_sched_ethernet_pub_config_err.tap
pubsub_sched_ethernet_sub_config_err.tap
pubsub_modules_test.tap
time_test.tap
xml_parser_test.tap'

PUBSUB_CLIENTSERVER_TAP_FILES='cli_self_test.tap
pubsub_server_test.tap
controller_device_pubsub_test.tap
pubsub_check_sign_failure_callback_sub_no_keys.tap
pubsub_check_sign_failure_callback_sub_unexpected_keys.tap'

PUBSUB_CLIENTSERVER_DYNAMIC_ONLY_TAP_FILES='pub_sub_communication_test.tap'

PYS2OPC_TAP_FILES=$'\nvalidation_pys2opc_client.tap
validation_pys2opc_client_server_disco.tap
validation_pys2opc_server.tap
validation_pys2opc_role_permissions.tap
pys2opc_server-0-read-write.py.tap
pys2opc_server-1-browse.py.tap
pys2opc_server-2-subscribe.py.tap
pys2opc_server-3-multi-connection-multi-request.py.tap'

AUDIT_TAP_FILES=$'\nclient_server_audit_test.tap'

EVENT_TAP_FILES=$'\nclient_server_events_test.tap'

ALARMS_TAP_FILES=$'\nclient_server_alarms_test.tap
client_demo_server_alarms_test.tap
toolkit_test_server_alarm_condition_delete.tap'

rm -f "${TAP_DIR}"/*.tap

if [ -z $S2OPC_PUBSUB_ONLY ]; then
   # Manage tests in tests/ directory
   if [ ! -f "${CLIENTSERVER_CTEST_FILE}" ]; then
       CLIENTSERVER_TEST_DIR=${BIN_DIR}/tests/ClientServer
       CLIENTSERVER_CTEST_FILE="${CLIENTSERVER_TEST_DIR}/CTestTestfile.cmake"
       TAP_DIR="${BIN_DIR}"
       sed -i "s|S2OPC_ROOT_DIR|${MY_DIR}|g" $CLIENTSERVER_CTEST_FILE
   fi

   if [ ! -f "${CLIENTSERVER_CTEST_FILE}" ]; then
       echo "No CTestTestfile in ${BIN_DIR}/tests/ClientServer or ${BUILD_DIR}/tests/ClientServer"
       echo "Is this a tagged release, or has CMake been run?"
       exit 1
   fi

   cd "${CLIENTSERVER_TEST_DIR}"
   if [ -z $S2OPC_EVENT_MANAGEMENT ]; then
       EXPECTED_TAP_FILES=$CLIENTSERVER_TAP_FILES
   else
       EXPECTED_TAP_FILES=$CLIENTSERVER_TAP_FILES$EVENT_TAP_FILES
       if [ -n $S2OPC_NODE_MANAGEMENT ]; then
          EXPECTED_TAP_FILES=$EXPECTED_TAP_FILES$ALARMS_TAP_FILES
       fi
   fi
   if [ -n "$S2OPC_HAS_AUDITING" ]; then
       EXPECTED_TAP_FILES=$EXPECTED_TAP_FILES$AUDIT_TAP_FILES
   fi
   if [ "$PYS2OPC_LIB_IS_PRESENT" == "0" ]; then
       run_ctest_suite ClientServer -E 'pys2opc*'
       CTEST_RET1=$?
   else
       EXPECTED_TAP_FILES=$EXPECTED_TAP_FILES$PYS2OPC_TAP_FILES
       run_ctest_suite ClientServer
       CTEST_RET1=$?
   fi

    # Manage tests in samples/ directory
    if [ ! -f "${CLIENTSERVER_SAMPLE_CTEST_FILE}" ]; then
       CLIENTSERVER_SAMPLE_DIR=${BIN_DIR}/samples/ClientServer
       CLIENTSERVER_SAMPLE_CTEST_FILE="${CLIENTSERVER_SAMPLE_DIR}/CTestTestfile.cmake"
       TAP_DIR="${BIN_DIR}"
       sed -i "s|S2OPC_ROOT_DIR|${MY_DIR}|g" $CLIENTSERVER_SAMPLE_CTEST_FILE
   fi

    if [ ! -f "${CLIENTSERVER_SAMPLE_CTEST_FILE}" ]; then
       echo "No CTestTestfile in ${BIN_DIR}/samples/ClientServer or ${BUILD_DIR}/samples/ClientServer"
       echo "Is this a tagged release, or has CMake been run?"
       exit 1
    fi

    cd "${CLIENTSERVER_SAMPLE_DIR}"
    run_ctest_suite ClientServer-samples
    CTEST_RET3=$?
else
   CTEST_RET1=0
   CTEST_RET3=0
fi

if [ -z $S2OPC_CLIENTSERVER_ONLY ]; then
   adduser --system mosquitto
   echo "per_listener_settings true" > ${BUILD_DIR}/bin/mosquitto.conf
   echo "password_file ${BUILD_DIR}/bin/mqttBroker_passwordFile.txt" >> ${BUILD_DIR}/bin/mosquitto.conf # load file to allow authentification with username and password
   echo "allow_anonymous true" >> ${BUILD_DIR}/bin/mosquitto.conf
   mosquitto -c ${BUILD_DIR}/bin/mosquitto.conf &

   MOSQUITTO_PID=$!

   if [ ! -f "${PUBSUB_CTEST_FILE}" ]; then
       PUBSUB_TEST_DIR=${BIN_DIR}/tests/PubSub
       PUBSUB_CTEST_FILE="${PUBSUB_TEST_DIR}/CTestTestfile.cmake"
       TAP_DIR="${BIN_DIR}"
       sed -i "s|S2OPC_ROOT_DIR|${MY_DIR}|g" $PUBSUB_CTEST_FILE
   fi

   if [ ! -f "${PUBSUB_CTEST_FILE}" ]; then
       echo "No CTestTestfile in ${BIN_DIR}/tests/PubSub or ${BUILD_DIR}/tests/PubSub"
       echo "Is this a tagged release, or has CMake been run?"
       exit 1
   fi

   cd "${PUBSUB_TEST_DIR}"
   EXPECTED_TAP_FILES=$EXPECTED_TAP_FILES$'\n'$PUBSUB_TAP_FILES
   if [ -z $S2OPC_PUBSUB_ONLY ]; then
       EXPECTED_TAP_FILES=$EXPECTED_TAP_FILES$'\n'$PUBSUB_CLIENTSERVER_TAP_FILES
       if [ -z $PUBSUB_STATIC_CONFIG ]; then
          EXPECTED_TAP_FILES=$EXPECTED_TAP_FILES$'\n'$PUBSUB_CLIENTSERVER_DYNAMIC_ONLY_TAP_FILES
       fi
   fi
   run_ctest_suite PubSub
   CTEST_RET2=$?
   kill $MOSQUITTO_PID
else
   CTEST_RET2=0
fi

CTEST_RET=$((CTEST_RET1+CTEST_RET2+CTEST_RET3))
EXPECTED_TAP_FILES=$(grep -v "^$" <<< "$EXPECTED_TAP_FILES") # remove blank lines
EXPECTED_TAP_FILES=$(sort <<< "$EXPECTED_TAP_FILES") # sort TAP files names
ACTUAL_TAP_FILES=$(LANG=C ls "${TAP_DIR}"/*.tap | sed "s|${TAP_DIR}/||")
ACTUAL_TAP_FILES=$(sort <<< "$ACTUAL_TAP_FILES") # sort TAP files names

if [ "$ACTUAL_TAP_FILES" != "$EXPECTED_TAP_FILES" ]; then
	echo "Missing or extra TAP files detected"
	echo
	# comm diff of two sorted TAP file lists (file1 = expected, file2 = actual):
	#   column 1: only in expected, column 2: only in actual, column 3: in both.
	# Flags name the columns to suppress (-23 = hide 2 and 3, print column 1).
	MISSING_TAP_FILES=$(comm -23 <(echo "$EXPECTED_TAP_FILES") <(echo "$ACTUAL_TAP_FILES"))
	# -13 = hide columns 1 and 3, print column 2: TAP files produced but not expected.
	UNEXPECTED_TAP_FILES=$(comm -13 <(echo "$EXPECTED_TAP_FILES") <(echo "$ACTUAL_TAP_FILES"))
	if [ -n "$MISSING_TAP_FILES" ]; then
		echo "Missing TAP files:"
		echo "$MISSING_TAP_FILES"
		echo
	fi
	if [ -n "$UNEXPECTED_TAP_FILES" ]; then
		echo "Unexpected TAP files:"
		echo "$UNEXPECTED_TAP_FILES"
	fi

	exit 1
fi

${MY_DIR}/tests/scripts/check-tap.py ${TAP_DIR}/*.tap && echo "All TAP files are well formed and free of failed tests" || exit 1

PYTHONPATH=${MY_DIR}/scripts ${MY_DIR}/tests/scripts/test_nodeset_utils.py && echo "All Nodeset tests passed" || exit 1

exit $CTEST_RET
