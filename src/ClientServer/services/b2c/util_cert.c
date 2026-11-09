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

#include "util_cert.h"

#include <stddef.h>

#include "sopc_pki_stack.h"

bool util_cert__check_application_uri(const SOPC_CertificateList* pCert, const char* applicationUri)
{
    SOPC_PKI_LeafProfile* pLeafProfile = NULL;
    uint32_t error = 0;
    SOPC_ReturnStatus status = SOPC_STATUS_INVALID_PARAMETERS;
    if (NULL != pCert && NULL != applicationUri)
    {
        // Empty profile: no security policy check, only the URI of the subjectAltName is configured
        status = SOPC_PKIProvider_CreateLeafProfile(NULL, &pLeafProfile);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_PKIProvider_LeafProfileSetURI(pLeafProfile, applicationUri);
    }
    if (SOPC_STATUS_OK == status)
    {
        status = SOPC_PKIProvider_CheckLeafCertificate(pCert, pLeafProfile, &error, NULL);
    }
    SOPC_PKIProvider_DeleteLeafProfile(&pLeafProfile);
    return SOPC_STATUS_OK == status;
}
