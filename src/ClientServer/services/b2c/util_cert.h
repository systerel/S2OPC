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
 * \brief Certificate checks shared by the services layer adaptations.
 */

#ifndef UTIL_CERT_H_
#define UTIL_CERT_H_

#include <stdbool.h>

#include "sopc_key_manager.h"

/**
 * \brief Checks that \p applicationUri is the URI of the subjectAltName of \p pCert.
 *
 * Only leaf properties are checked (CommonName presence and URI), the PKI validation shall be done separately.
 *
 * \param pCert           The certificate to check (single certificate).
 * \param applicationUri  The expected application URI (zero-terminated string).
 *
 * \return true if the URI matches, false otherwise (including invalid parameters or memory failure).
 */
bool util_cert__check_application_uri(const SOPC_CertificateList* pCert, const char* applicationUri);

#endif /* UTIL_CERT_H_ */
