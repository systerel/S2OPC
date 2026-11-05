#!/usr/bin/env python3
# -*- coding: utf-8 -*-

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

from opcua import ua
import sys
import copy

allServerCapabilities = ["DA",  "HD",  "AC",   "HE",  "GDS", "LDS", "DI", "ADI", "FDI", "FDIC", "PLC", "S95"]

# The Discovery Server only accepts RegisterServer2 on a secured channel and for the ServerUri matching the client
# certificate ApplicationUri (OPC UA Part 4 v1.05.07 5.5.5.1 and 5.5.6).
# ownServerUri is the ApplicationUri of client_2k_cert used on secured channels.
# Scenarios with several registered servers are covered through local services in toolkit_test_server_local_service.
ownServerUri = "urn:S2OPC:localhost"
foreignServerUri = "urn:S2OPC:RegisteredServer"
defaultAddress = "opc.tcp://localhost:4841"
registeredAddress = "opc.tcp://test:1000"

def is_secured(client):
    """Returns True if the client secure channel authenticates the client (security mode not None)."""
    return client.security_policy.Mode != ua.MessageSecurityMode.None_

def nominal_error(client):
    """Returns the error expected for a nominal registration on the current channel, None if it shall succeed."""
    return None if is_secured(client) else ua.uaerrors.BadSecurityModeInsufficient

def check_register(client, logger, label, params, expectedError):
    """Sends a RegisterServer2 request and logs whether it fails with expectedError (or succeeds if None).
    Returns the configuration results when the request succeeded, None otherwise."""
    expectedName = 'Good' if expectedError is None else expectedError.__name__
    try:
        configResults = client.uaclient.register_server2(params)
    except Exception as e:
        logger.add_test('{}. Expecting {} == {}'.format(label, expectedName, type(e).__name__),
                        expectedError is not None and isinstance(e, expectedError))
        return None
    if expectedError is None:
        logger.add_test('{}. Expecting Good == 0x{:02X}'.format(label, configResults[0].value),
                        ua.uatypes.StatusCode("Good") == configResults[0])
    else:
        logger.add_test('{}. Expecting {} != Good'.format(label, expectedName), False)
    return configResults

def register_server2_test(client, logger):
    # RegisterServer2 test

    # Nominal behavior: IsOnline = True
    params = ua.RegisterServer2Parameters()
    params.Server.ServerUri = ownServerUri
    params.Server.ProductUri = "urn:S2OPC:RegisteredServer"
    serverName = ua.uatypes.LocalizedText()
    serverName.Locale = "en"
    serverName.Text = "MyServer registered"
    params.Server.ServerNames.append(serverName)
    params.Server.DiscoveryUrls.append("opc.tcp://localhost:4841")

    mdnsConfig = ua.MdnsDiscoveryConfiguration()
    mdnsConfig.MdnsServerName = "MyServer registered with mDNS config"
    # all authorized identifier capabilities
    mdnsConfig.ServerCapabilities = allServerCapabilities
    params.DiscoveryConfiguration.append(mdnsConfig)

    check_register(client, logger, 'RegisterServer2 test - nominal register IsOnline=True', params,
                   nominal_error(client))

    # Nominal behavior: IsOnline = False
    copyParams = copy.deepcopy(params)
    copyParams.Server.IsOnline = False
    check_register(client, logger, 'RegisterServer2 test - nominal register IsOnline=False', copyParams,
                   nominal_error(client))

    # ServerUri not matching the client certificate (secured channel) or channel without client authentication
    for isOnline in [True, False]:
        degParams = copy.deepcopy(params)
        degParams.Server.ServerUri = foreignServerUri
        degParams.Server.IsOnline = isOnline
        check_register(client, logger,
                       'RegisterServer2 test - foreign ServerUri register IsOnline={}'.format(isOnline), degParams,
                       ua.uaerrors.BadServerUriInvalid if is_secured(client)
                       else ua.uaerrors.BadSecurityModeInsufficient)

    # Empty server Uri
    degParams = copy.deepcopy(params)
    degParams.Server.ServerUri = None
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadServerUriInvalid:
        logger.add_test('RegisterServer2 test - empty ServerUri register failed with BadServerUri', True)
    except:
        logger.add_test('RegisterServer2 test - empty ServerUri register failed. Expected BadServerUri != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - empty ServerUri register failed. Expected BadServerUri != Good',
                        False)

    # Empty product Uri
    degParams = copy.deepcopy(params)
    degParams.Server.ProductUri = None
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadInvalidArgument:
        logger.add_test('RegisterServer2 test - empty ProductUri register failed with BadInvalidArgument', True)
    except:
        logger.add_test('RegisterServer2 test - empty ProductUri register failed. Expected BadInvalidArgument != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - empty ProductUri register failed. Expected BadInvalidArgument != Good',
                        False)

    # Empty server names
    degParams = copy.deepcopy(params)
    degParams.Server.ServerNames = []
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadServerNameMissing:
        logger.add_test('RegisterServer2 test - empty ServerNames register failed with BadServerNameMissing', True)
    except:
        logger.add_test('RegisterServer2 test - empty ServerNames register failed. Expected BadServerNameMissing != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - empty ServerNames register failed. Expected BadServerNameMissing != Good',
                        False)

    # Invalid ApplicationType (client)
    degParams = copy.deepcopy(params)
    degParams.Server.ServerType = ua.uaprotocol_auto.ApplicationType.Client
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadInvalidArgument:
        logger.add_test('RegisterServer2 test - invalid ApplicationType (client) register failed with BadInvalidArgument', True)
    except:
        logger.add_test('RegisterServer2 test - invalid ApplicationType (client) register failed. Expected BadInvalidArgument != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - invalid ApplicationType (client) register failed. Expected BadInvalidArgument != Good',
                        False)

    # Empty discovery URLs
    degParams = copy.deepcopy(params)
    degParams.Server.DiscoveryUrls = []
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadDiscoveryUrlMissing:
        logger.add_test('RegisterServer2 test - empty ServerNames register failed with BadDiscoveryUrlMissing', True)
    except:
        logger.add_test('RegisterServer2 test - empty ServerNames register failed. Expected BadDiscoveryUrlMissing != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - empty ServerNames register failed. Expected BadDiscoveryUrlMissing != Good',
                        False)

    # Define unsupported semaphoreFilePAth
    degParams = copy.deepcopy(params)
    degParams.Server.SemaphoreFilePath = "/tmp/MyServerSemaphoreFile"
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadSempahoreFileMissing:
        logger.add_test('RegisterServer2 test - unsupported SemaphoreFilePath register failed with BadSemaphoreFileMissing', True)
    except:
        logger.add_test('RegisterServer2 test - unsupported SemaphoreFilePath register failed. Expected BadSemaphoreFileMissing != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - unsupported SemaphoreFilePath register failed. Expected BadSemaphoreFileMissing != Good',
                        False)

    # Define no discovery configuration
    degParams = copy.deepcopy(params)
    degParams.DiscoveryConfiguration = []
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadInvalidArgument:
        logger.add_test('RegisterServer2 test - no discovery configuration register failed with BadInvalidArgument', True)
    except:
        logger.add_test('RegisterServer2 test - no discovery configuration register failed. Expected BadInvalidArgument != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - no discovery configuration register failed. Expected BadInvalidArgument != Good',
                        False)


    # Define several discovery configuration (no mDNS)
    degParams = copy.deepcopy(params)
    degParams.DiscoveryConfiguration = []
    degParams.DiscoveryConfiguration.append(ua.UserIdentityToken())
    degParams.DiscoveryConfiguration.append(ua.UserIdentityToken())
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadInvalidArgument:
        logger.add_test('RegisterServer2 test - no mDNS discovery configuration register failed with BadInvalidArgument', True)
    except:
        logger.add_test('RegisterServer2 test - no mDNS discovery configuration register failed. Expected BadInvalidArgument != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - no mDNS discovery configuration register failed. Expected BadInvalidArgument != Good',
                        False)

    # Define several discovery configuration (several mDNS)
    degParams = copy.deepcopy(params)
    degParams.DiscoveryConfiguration.append(ua.UserIdentityToken())
    degParams.DiscoveryConfiguration.append(ua.UserIdentityToken())
    degParams.DiscoveryConfiguration.append(degParams.DiscoveryConfiguration[0])
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadInvalidArgument:
        logger.add_test('RegisterServer2 test - several mDNS discovery configuration register failed with BadInvalidArgument', True)
    except:
        logger.add_test('RegisterServer2 test - several mDNS discovery configuration register failed. Expected BadInvalidArgument != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - several mDNS discovery configuration register failed. Expected BadInvalidArgument != Good',
                        False)

    # Define several discovery configuration (only one mDNS)
    degParams = copy.deepcopy(params)
    degParams.DiscoveryConfiguration.append(ua.UserIdentityToken())
    degParams.DiscoveryConfiguration.append(ua.UserIdentityToken())
    configResults = check_register(client, logger,
                                   'RegisterServer2 test - several discovery with only 1 mDNS configuration register',
                                   degParams, nominal_error(client))
    if configResults is not None:
        logger.add_test('RegisterServer2 test - several discovery with only 1 mDNS configuration register. Expected configurationResult[1] == BadNotSupported: found 0x{:02X}'.format(configResults[1].value),
                        ua.uatypes.StatusCode("BadNotSupported") == configResults[1])
        logger.add_test('RegisterServer2 test - several discovery with only 1 mDNS configuration register. Expected configurationResult[2] == BadNotSupported: found 0x{:02X}'.format(configResults[2].value),
                        ua.uatypes.StatusCode("BadNotSupported") == configResults[2])

    # Define 1 mDNS configuration with an invalid server capability
    degParams = copy.deepcopy(params)
    degParams.DiscoveryConfiguration[0].ServerCapabilities.pop() # remove a valid server capability
    degParams.DiscoveryConfiguration[0].ServerCapabilities.append("BEE") # add an invalid server capability
    try:
        configResults = client.uaclient.register_server2(degParams)
    except ua.uaerrors._auto.BadInvalidArgument:
        logger.add_test('RegisterServer2 test - mDNS discovery config with invalid capability register failed with BadInvalidArgument', True)
    except:
        logger.add_test('RegisterServer2 test - mDNS discovery config with invalid capability register failed. Expected BadInvalidArgument != {}'
                        .format(sys.exc_info()[0]),
                        False)
    else:
        logger.add_test('RegisterServer2 test - mDNS discovery config with invalid capability register failed. Expected BadInvalidArgument != Good',
                        False)

    # Restore empty record: IsOnline = False
    copyParams = copy.deepcopy(params)
    copyParams.Server.IsOnline = False
    check_register(client, logger, 'RegisterServer2 test - nominal register IsOnline=False', copyParams,
                   nominal_error(client))

def local_register_server2(client, logger, name, address, capabilities, isOnline, expectedError=None):
    """Registers ownServerUri with the given server name, discovery URL and mDNS capabilities."""
    params = ua.RegisterServer2Parameters()
    params.Server.IsOnline = isOnline
    params.Server.ServerUri = ownServerUri
    params.Server.ProductUri = "urn:S2OPC:{}".format(name)
    serverName = ua.uatypes.LocalizedText()
    serverName.Locale = "en"
    serverName.Text = name
    params.Server.ServerNames.append(serverName)
    params.Server.DiscoveryUrls.append(address)

    mdnsConfig = ua.MdnsDiscoveryConfiguration()
    mdnsConfig.MdnsServerName = name
    mdnsConfig.ServerCapabilities = capabilities
    params.DiscoveryConfiguration.append(mdnsConfig)

    check_register(client, logger,
                   'FindServers(OnNetwork) test - register ServerName={} IsOnline={}'.format(name, isOnline),
                   params, expectedError)

def find_servers_on_network_test(client, logger):
    # No filters in FindServersOnNetworkRequest by default
    params = ua.FindServersOnNetworkParameters()

    # Register 1 server and retrieve it (refused on a channel without client authentication)
    local_register_server2(client, logger, "TestServer1", defaultAddress, allServerCapabilities, True,
                           nominal_error(client))
    results = client.uaclient.find_servers_on_network(params)
    if is_secured(client):
        logger.add_test('FindServersOnNetwork test - expect 1 registered server "{}"'
                        .format("TestServer1"),
                        (1 == len(results.Servers) and
                         "TestServer1" == results.Servers[0].ServerName and
                         defaultAddress == results.Servers[0].DiscoveryUrl and
                         allServerCapabilities == results.Servers[0].ServerCapabilities)
                        )

        # Register 2 times same server: expect only last record to be returned
        local_register_server2(client, logger, "TestServer1", registeredAddress, ["LDS"], True)
        results = client.uaclient.find_servers_on_network(params)
        logger.add_test('FindServersOnNetwork test - expect only 1 registered server "{}" with last record content'
                        .format("TestServer1"),
                        (1 == len(results.Servers) and
                         "TestServer1" == results.Servers[0].ServerName and
                         registeredAddress == results.Servers[0].DiscoveryUrl and
                         ["LDS"] == results.Servers[0].ServerCapabilities)
                        )

        # Refused registration of a foreign ServerUri does not change the record
        degParams = ua.RegisterServer2Parameters()
        degParams.Server.ServerUri = foreignServerUri
        degParams.Server.ProductUri = foreignServerUri
        serverName = ua.uatypes.LocalizedText()
        serverName.Text = "Foreign"
        degParams.Server.ServerNames.append(serverName)
        degParams.Server.DiscoveryUrls.append(defaultAddress)
        mdnsConfig = ua.MdnsDiscoveryConfiguration()
        mdnsConfig.MdnsServerName = "Foreign"
        degParams.DiscoveryConfiguration.append(mdnsConfig)
        check_register(client, logger, 'FindServersOnNetwork test - foreign ServerUri register', degParams,
                       ua.uaerrors.BadServerUriInvalid)
        results = client.uaclient.find_servers_on_network(params)
        logger.add_test('FindServersOnNetwork test - expect record unchanged after refused registration',
                        (1 == len(results.Servers) and
                         "TestServer1" == results.Servers[0].ServerName and
                         registeredAddress == results.Servers[0].DiscoveryUrl)
                        )

    # UnRegister the server and check not present anymore
    local_register_server2(client, logger, "TestServer1", defaultAddress, allServerCapabilities, False,
                           nominal_error(client))
    results = client.uaclient.find_servers_on_network(params)
    logger.add_test('FindServersOnNetwork test - expect 0 registered server',
                    0 == len(results.Servers))

def check_self_in_find_servers_response(defaultAddress, server):
    return ("urn:S2OPC:localhost" == server.ApplicationUri and
            1 == len(server.DiscoveryUrls) and
            defaultAddress == server.DiscoveryUrls[0])

def find_servers_test(client, logger):
    # Note: LocaleIds are not tested here because it is already done in UACTT

    # No filters in FindServers by default
    params = ua.FindServersParameters()

    # Register 0 servers: retrieve server-Self
    Servers = client.uaclient.find_servers(params)
    logger.add_test('FindServers test - expect 0 registered server but self returned "{}"'
                    .format("urn:S2OPC:localhost"),
                    (1 == len(Servers) and
                     check_self_in_find_servers_response(defaultAddress, Servers[0]))
                    )

    if is_secured(client):
        # Register 1 server (same ServerUri as self, different URL) and retrieve it
        local_register_server2(client, logger, "TestServer1", registeredAddress, allServerCapabilities, True)
        Servers = client.uaclient.find_servers(params)
        logger.add_test('FindServers test - expect 1 registered server "{}" + self'
                        .format(ownServerUri),
                        (2 == len(Servers) and
                         ownServerUri == Servers[0].ApplicationUri and
                         registeredAddress == Servers[0].DiscoveryUrls[0] and
                         check_self_in_find_servers_response(defaultAddress, Servers[1]))
                        )

        # Filter using a serverUri not registered: expect no server
        params.ServerUris = [foreignServerUri]
        Servers = client.uaclient.find_servers(params)
        logger.add_test('FindServers test - filter with foreign serverUri: expect 0 server',
                        0 == len(Servers))
        params.ServerUris = []

        # UnRegister the server and check not present anymore
        local_register_server2(client, logger, "TestServer1", registeredAddress, allServerCapabilities, False)
        Servers = client.uaclient.find_servers(params)
        logger.add_test('FindServers test - expect 0 registered server + self',
                        1 == len(Servers) and
                        check_self_in_find_servers_response(defaultAddress, Servers[0]))


def discovery_server_tests(client, logger):
    register_server2_test(client, logger)
    find_servers_on_network_test(client, logger)
    find_servers_test(client, logger)
