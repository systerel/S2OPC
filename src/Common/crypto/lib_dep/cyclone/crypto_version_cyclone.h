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
 * \brief CycloneCRYPTO version helper, used to select the library API depending on its version.
 */

#ifndef SOPC_CRYPTO_VERSION_CYCLONE_H_
#define SOPC_CRYPTO_VERSION_CYCLONE_H_

#include "core/crypto.h"

/* Encodes a CycloneCRYPTO version x.y.z as a single comparable integer */
#define SOPC_CYCLONE_VERSION(major, minor, rev) (10000 * (major) + 100 * (minor) + (rev))

/* Version of the CycloneCRYPTO library used to compile S2OPC */
#define SOPC_CYCLONE_CRYPTO_VERSION \
    SOPC_CYCLONE_VERSION(CYCLONE_CRYPTO_MAJOR_VERSION, CYCLONE_CRYPTO_MINOR_VERSION, CYCLONE_CRYPTO_REV_NUMBER)

#endif /* SOPC_CRYPTO_VERSION_CYCLONE_H_ */
