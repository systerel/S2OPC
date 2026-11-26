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

#ifndef SOPC_ADDRESS_SPACE_ACCESS_H_
#define SOPC_ADDRESS_SPACE_ACCESS_H_

#include <stdbool.h>

#include "sopc_builtintypes.h"
#include "sopc_types.h"

/**
 * \brief AddressSpace Access module provides controlled access to address space.
 *        This might be used to access address space during configuration phase
 *        or during a method call.
 *
 * \note  AddressSpace is managed by services layer and shall not be accessed unless
 *        an AddressSpaceAccess instance is provided by the S2OPC API.
 *
 * \warning AddressSpaceAccess operations are not thread-safe,
 *          concurrent access shall be managed by caller if caller wants to do some.
 */

typedef struct _SOPC_AddressSpaceAccess SOPC_AddressSpaceAccess;

/**
 * \brief Read an attribute and retrieve its value as a Variant.
 *
 * \param addSpaceAccess  The AddressSpace Access used for read operation
 * \param nodeId          The NodeId of a node in the AddressSpace
 * \param attribId        The AttributeId to read in the node
 * \param[out] outValue   The pointer in which the Variant containing the read result will be returned.
 *   - It must be pointing to NULL as input parameter.
 *   - After use, the returned value shall be cleared (SOPC_Variant_Clear) and freed (SOPC_Free) by caller.
 *
 * \return SOPC_GoodGenericStatus in case of success with an allocated \p outValue, otherwise:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL)
 *         - OpcUa_BadNodeIdUnknown: if provided \p nodeId is not present in AddressSpace
 *         - OpcUa_BadNotImplemented: if the requested attribute is not implemented
 *                                    (it might also be invalid for concerned node in this case)
 *         - OpcUa_BadDataUnavailable: if the requested \p attribId is not present (typical case of an optional
 *                                     or unallocated AttributeId)
 *         - OpcUa_BadOutOfMemory: if Variant allocation failed
 *
 * \warning The following attributes are not supported and will lead to return an OpcUa_BadNotImplemented status:
 *          - ContainsNoLoops
 *          - InverseName
 *          - Symmetric
 *          - MinimumSamplingInterval
 *          - UserAccessLevel
 *          - UserExecutable
 *          User related attributes will never be provided since behavior is dynamic.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_ReadAttribute(const SOPC_AddressSpaceAccess* addSpaceAccess,
                                                      const SOPC_NodeId* nodeId,
                                                      SOPC_AttributeId attribId,
                                                      SOPC_Variant** outValue);

/**
 * \brief Read Value attribute content with Status and Source Timestamp metadata.
 *
 * \param addSpaceAccess     The AddressSpace Access used for read operation
 * \param nodeId             The NodeId of a Variable/VariableType node in the AddressSpace
 * \param optNumRange        (Optional) The numeric range to use to read value, it shall be NULL if no range requested.
 * \param[out] outDataValue  The pointer in which the DataValue containing the read Value result will be returned.
 *                           It contains the Value as a Variant and the associated StatusCode and Source Timestamp.
 *   - It must be pointing to NULL as input parameter.
 *   - After use, the returned value shall be cleared (SOPC_DataValue_Clear) and freed (SOPC_Free) by caller.
 *
 * \return SOPC_GoodGenericStatus in case of success with an allocated \p outValue, otherwise:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL except if optional)
 *         - OpcUa_BadNodeIdUnknown: if provided \p nodeId is not present in AddressSpace
 *         - OpcUa_BadNotImplemented: if the requested attribute is not implemented
 *                                    (it might also be invalid for concerned node in this case)
 *         - OpcUa_BadOutOfMemory: if DataValue/Variant allocation failed
 *         - OpcUa_BadIndexRangeInvalid: if numeric range provided is invalid
 *         - OpcUa_BadIndexRangeNoData: if there is no data for the numeric range provided
 *
 * \note Server Timestamp is never set in returned value since current date on read is used for OPC UA service.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_ReadValue(const SOPC_AddressSpaceAccess* addSpaceAccess,
                                                  const SOPC_NodeId* nodeId,
                                                  const SOPC_NumericRange* optNumRange,
                                                  SOPC_DataValue** outDataValue);

/**
 * \brief Write Value attribute content with Status and Source Timestamp metadata.
 *
 * \param addSpaceAccess       The AddressSpace Access used for write operation
 * \param nodeId               The NodeId of a Variable/VariableType node in the AddressSpace
 * \param optNumRange          (Optional) The numeric range to write in the targeted node with the given value,
 *                                        it shall be NULL if no range requested (complete write of target value).
 * \param value                The value to write into the Variable/VariableType node.
 * \param optStatus            (Optional) The status code to associate with the value written,
 *                                        NULL if previous value shall be kept.
 * \param optSourceTimestamp   (Optional) The source timestamp as OPC UA DateTime to associate with the value written,
 *                                        NULL if previous source timestamp shall be kept,
 *                                        0 if the current time shall be set.
 * \param optSourcePicoSeconds (Optional) The source timestamp picoseconds part to associate with the value written,
 *                                        it shall be NULL if \p optSourceTimestamp is NULL,
 *                                        it might be NULL or set to 0 if the current time shall be set.
 *
 * \return SOPC_GoodGenericStatus in case of success, otherwise:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL, incoherent parameters)
 *         - OpcUa_BadNodeIdUnknown: if provided \p nodeId is not present in AddressSpace
 *         - OpcUa_BadWriteNotSupported: if status code and/or timestamp provided but access level is read only
 *                                       (not applicable in case of constant address space: see note)
 *         - OpcUa_BadNotImplemented: if the requested attribute is not implemented
 *                                    (it might also be invalid for concerned node in this case)
 *         - OpcUa_BadOutOfMemory: if an allocation failed during write operation
 *         - OpcUa_BadIndexRangeInvalid: if numeric range provided is invalid
 *         - OpcUa_BadIndexRangeNoData: if there is no data for the numeric range provided
 *         - OpcUa_BadIndexRangeDataMismatch: if \p value does not match the numeric range provided
 *
 *
 * \warning No typechecking is implemented in this operation for now (value write will succeed),
 *          it is responsibility of caller to check the Value complies with the Variable DataType.
 *
 * \note In particular case of constant address space, or "read-only nodes", only the Value attribute is modifiable.
 *       In this latter case, the optional parameters are inhibited and a warning trace is logged
 *       when status/timestamp is set with a custom value (different from Good / 0).
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_WriteValue(SOPC_AddressSpaceAccess* addSpaceAccess,
                                                   const SOPC_NodeId* nodeId,
                                                   const SOPC_NumericRange* optNumRange,
                                                   const SOPC_Variant* value,
                                                   const SOPC_StatusCode* optStatus,
                                                   const SOPC_DateTime* optSourceTimestamp,
                                                   const uint16_t* optSourcePicoSeconds);

/**
 * \brief Get a fresh numeric node Id from the namespace \p nsIndex in \p addSpaceAccess,
 *        and copy it to the out parameter \p freshNodeId
 *
 * \param addSpaceAccess   The AddressSpace Access used for write operation
 * \param nsIndex          The Namespace index of the fresh nodeId requested
 * \param[out] freshNodeId A valid pointer to the nodeId which will receive the fresh nodeId.
 *
 * \warning \p nsIndex value should be less or equal to the maximum NS index in address space,
 *          using a value greater than the number of addresspace namespaces
 *          will make grow the array (of maximum numeric Ids) size to this \p nsIndex value
 *          without any prior check.
 *
 * \return SOPC_GoodGenericStatus in case of success, otherwise:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL, incoherent parameters)
 *         - OpcUa_BadNodeIdInvalid: if obtaining a fresh nodeId failed.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_GetFreshNodeId(SOPC_AddressSpaceAccess* addSpaceAccess,
                                                       uint16_t nsIndex,
                                                       SOPC_NodeId* freshNodeId);

/**
 * \brief Add a Variable node into the AddressSpace with given attributes and references to its parent and type.
 *
 * \param addSpaceAccess        The AddressSpace Access used for AddNodes operation
 * \param parentNodeId          The ExpandedNodeId of the parent node in AddressSpace for the variable to add.
 *                              Only "local" NodeId are supported for now
 *                              (ServerIndex shall be 0 and NamespaceUri is ignored).
 *                              Parent node characteristics shall be compliant to add the new Variable node as a child.
 *                              See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param refToParentTypeId     The NodeId of the reference type used for reference between parent node and
 *                              new variable node. E.g. Organizes, HasComponent, etc.
 *                              ReferenceType shall be compliant with parent node and variable node characteristics.
 *                              See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param newNodeId             The fresh NodeId for the new variable to add.
 *                              It shall not already exist in AddressSpace.
 * \param browseName            The QualifiedName used when browsing the AddressSpace for the new variable node.
 *                              It shall be unique in the parent node children.
 * \param varAttributes         The attributes defined for the new variable node.
 *                              The following attributes combination are not supported and will make addition fail:
 *                              WriteMask or UserWriteMask,
 *                              UserAccessLevel,
 *                              NoOfArrayDimensions without ArrayDimensions,
 *                              MinimumSamplingInterval != 0,
 * \param typeDefId             The ExpandedNodeId of the type definition node in AddressSpace for the variable to add.
 *                              E.g. BaseDataVariable, PropertyType, etc.
 *                              Only "local" NodeId are supported for now (ServerIndex shall be 0 and NamespaceUri
 *                              ignored).
 *                              Type characteristics shall be compliant to add the Variable into the parent node
 *                              indicated.
 *                              See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param addChildNodesFromType A flag to activate automatic generation of child nodes based on the variable type
 *                              definition (only mandatory nodes by default, see note).
 *
 * \return SOPC_GoodGenericStatus in case of success,
 *         SOPC_UncertainStatusMask if variable node is created but
 *         a (partial) failure occurred during its automatic child nodes creation based on TypeDefinition,
 *         otherwise address space is unchanged for the following errors:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL)
 *         - OpcUa_BadServiceUnsupported: if the AddressSpace does not support to add Variable node dynamically.
 *                                        Note: XML loaded AddressSpace supports this operation.
 *         - OpcUa_BadNodeIdExists: if \p newNodeId already exists in AddressSpace
 *         - OpcUa_BadParentNodeIdInvalid: if \p parentNodeId is unknown
 *         - OpcUa_BadReferenceNotAllowed: the \p refToParentTypeId (Organizes, HasComponent, etc.) is not compliant
 *                                         regarding the parent node characteristics.
 *                                         See OPC UA specifications part 3 for constraints
 *                                         and logs for detail in case of error.
 *         - OpcUa_BadTypeDefinitionInvalid: the \p typeDefId (BaseDataVariable, PropertyType, etc.) is unknown
 *                                           or is not compliant regarding the Variable characteristics and
 *                                           its relation to parent node.
 *                                           See OPC UA specifications part 3 for constraints
 *                                           and logs for detail in case of error.
 *         - OpcUa_BadBrowseNameDuplicated: if \p browseName is not unique in parent node.
 *         - OpcUa_BadNodeAttributesInvalid: if \p varAttributes contains unsupported attributes.
 *                                           See logs for detail in case of error.
 *         - OpcUa_BadOutOfMemory: if an allocation failed during add node operation
 *
 * \note: Add variable node operation includes creation of mutual references with parent / type.
 *        Inverse reference from type to new node is added by default. This reference creation
 *        can be avoided by setting S2OPC_NODE_ADD_INVERSE_TYPEDEF=0 at compile time.
 *
 * \note: Children of the Variable that might declared as mandatory in the \p typeDefId
 *        are generated automatically by this operation.
 *        Optional nodes can also be added by setting S2OPC_NODE_ADD_OPTIONAL=1 at compile time.
 *        Only children with an 'Aggregates' reference type or sub-type are added.
 *        Children with 'Organizes' and 'HasEventSource' reference types are ignored.
 *
 * \note: The uniqueness of the BrowseName among the parent's references of the added node is checked by default.
 *        This check may be avoided by setting S2OPC_NODE_DISABLE_CHECK_UNIQUENESS_BROWSENAME=1 at compile time.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_AddVariableNode(SOPC_AddressSpaceAccess* addSpaceAccess,
                                                        const SOPC_ExpandedNodeId* parentNodeId,
                                                        const SOPC_NodeId* refToParentTypeId,
                                                        const SOPC_NodeId* newNodeId,
                                                        const SOPC_QualifiedName* browseName,
                                                        const OpcUa_VariableAttributes* varAttributes,
                                                        const SOPC_ExpandedNodeId* typeDefId,
                                                        const bool addChildNodesFromType);

/**
 * \brief Add an Object node into the AddressSpace with given attributes and references to its parent and type.
 *
 * \param addSpaceAccess        The AddressSpace Access used for AddNodes operation
 * \param parentNodeId          The ExpandedNodeId of the parent node in AddressSpace for the Object to add.
 *                              Only "local" NodeId are supported for now
 *                              (ServerIndex shall be 0 and NamespaceUri is ignored).
 *                              Parent node characteristics shall be compliant to add the new Object node as a child.
 *                              See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param refToParentTypeId     The NodeId of the reference type used for reference between parent node and new Object
 *                              node.
 *                              E.g. Organizes, HasComponent, etc.
 *                              ReferenceType shall be compliant with parent node and Object node characteristics.
 *                              See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param newNodeId             The fresh NodeId for the new Object to add. It shall not already exist in AddressSpace.
 * \param browseName            The QualifiedName used when browsing the AddressSpace for the new Object node.
 *                              It shall be unique in the parent node children.
 * \param objAttributes         The attributes defined for the new Object node.
 *                              The following attributes combination are not supported and will make addition fail:
 *                              WriteMask or UserWriteMask.
 * \param typeDefId             The ExpandedNodeId of the type definition node in AddressSpace for the variable to add.
 *                              E.g. BaseDataVariable, PropertyType, etc.
 *                              Only "local" NodeId are supported for now (ServerIndex shall be 0 and NamespaceUri
 *                              ignored).
 *                              Type characteristics shall be compliant to add the Variable into the parent node
 *                              indicated. See OPC UA specifications part 3 for constraints and returned error code
 *                              for details.
 * \param addChildNodesFromType A flag to activate automatic generation of child nodes based on the object type
 *                              definition (only mandatory nodes by default, see note)
 *
 * \return SOPC_GoodGenericStatus in case of success,
 *         SOPC_UncertainStatusMask if object node is created but
 *         a (partial) failure occurred during its automatic child nodes creation based on TypeDefinition,
 *         otherwise address space is unchanged for the following errors:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL)
 *         - OpcUa_BadServiceUnsupported: if the AddressSpace does not support to add Object node dynamically.
 *                                        Note: XML loaded AddressSpace supports this operation.
 *         - OpcUa_BadNodeIdExists: if \p newNodeId already exists in AddressSpace
 *         - OpcUa_BadParentNodeIdInvalid: if \p parentNodeId is unknown
 *         - OpcUa_BadReferenceNotAllowed: the \p refToParentTypeId (Organizes, HasComponent, etc.) is not compliant
 *                                         regarding the parent node characteristics.
 *                                         See OPC UA specifications part 3 for constraints
 *                                         and logs for detail in case of error.
 *         - OpcUa_BadTypeDefinitionInvalid: the \p typeDefId (BaseObjectType, FolderType, etc.) is unknown
 *                                           or is not compliant regarding the Object characteristics and
 *                                           its relation to parent node.
 *                                           See OPC UA specifications part 3 for constraints
 *                                           and logs for detail in case of error.
 *         - OpcUa_BadBrowseNameDuplicated: if \p browseName is not unique in parent node.
 *         - OpcUa_BadNodeAttributesInvalid: if \p objAttributes contains unsupported attributes.
 *                                           See logs for detail in case of error.
 *         - OpcUa_BadOutOfMemory: if an allocation failed during add node operation
 *
 * \note: Add Object node operation includes creation of mutual references with parent / type.
 *        Inverse reference from type to new node is added by default. This reference creation
 *        can be avoided by setting S2OPC_NODE_ADD_INVERSE_TYPEDEF=0 at compile time.
 *
 * \note: Children of the Object that might declared as mandatory in the \p typeDefId
 *        are generated automatically by this operation.
 *        Optional nodes can also be added by setting S2OPC_NODE_ADD_OPTIONAL=1 at compile time.
 *        Only children with an 'Aggregates' reference type or sub-type are added.
 *        Children with 'Organizes' and 'HasEventSource' reference types are ignored.
 *
 * \note: The uniqueness of the BrowseName among the parent's references of the added node is checked by default.
 *        This check may be avoided by setting S2OPC_NODE_DISABLE_CHECK_UNIQUENESS_BROWSENAME=1 at compile time.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_AddObjectNode(SOPC_AddressSpaceAccess* addSpaceAccess,
                                                      const SOPC_ExpandedNodeId* parentNodeId,
                                                      const SOPC_NodeId* refToParentTypeId,
                                                      const SOPC_NodeId* newNodeId,
                                                      const SOPC_QualifiedName* browseName,
                                                      const OpcUa_ObjectAttributes* objAttributes,
                                                      const SOPC_ExpandedNodeId* typeDefId,
                                                      const bool addChildNodesFromType);

/**
 * \brief Add an Method node into the AddressSpace with given attributes and reference to its parent.
 *
 * \param addSpaceAccess    The AddressSpace Access used for AddNodes operation
 * \param parentNodeId      The ExpandedNodeId of the parent node in AddressSpace for the Method to add.
 *                          Only "local" NodeId are supported for now
 *                          (ServerIndex shall be 0 and NamespaceUri is ignored).
 *                          Parent node characteristics shall be compliant to add the new Method node as a child.
 *                          See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param refToParentTypeId The NodeId of the reference type used for reference between parent node and new Method
 *                          node. E.g. Organizes, HasComponent, etc.
 *                          ReferenceType shall be compliant with parent
 *                          node and Method node characteristics.
 *                          See OPC UA specifications part 3 for constraints and returned error code for details.
 * \param newNodeId         The fresh NodeId for the new Method to add. It shall not already exist in AddressSpace.
 * \param browseName        The QualifiedName used when browsing the AddressSpace for the new Method node.
 *                          It shall be unique in the parent node children.
 * \param metAttributes     The attributes defined for the new Method node.
 *                          The following attributes combination are not supported and will make addition fail:
 *                          WriteMask or UserWriteMask, Executable or UserExecutable
 *
 * \return SOPC_GoodGenericStatus in case of success,
 *         otherwise address space is unchanged for the following errors:
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL)
 *         - OpcUa_BadServiceUnsupported: if the AddressSpace does not support to add Method node dynamically.
 *                                        Note: XML loaded AddressSpace supports this operation.
 *         - OpcUa_BadNodeIdExists: if \p newNodeId already exists in AddressSpace
 *         - OpcUa_BadParentNodeIdInvalid: if \p parentNodeId is unknown
 *         - OpcUa_BadReferenceNotAllowed: the \p refToParentTypeId (Organizes, HasComponent, etc.) is not compliant
 *                                         regarding the parent node characteristics.
 *                                         See OPC UA specifications part 3 for constraints
 *                                         and logs for detail in case of error.
 *         - OpcUa_BadBrowseNameDuplicated: if \p browseName is not unique in parent node.
 *         - OpcUa_BadNodeAttributesInvalid: if \p metAttributes contains unsupported attributes.
 *                                           See logs for detail in case of error.
 *         - OpcUa_BadOutOfMemory: if an allocation failed during add node operation
 *
 * \note: Add Method node operation includes creation of mutual references with parent / type.
 *        Inverse reference from type to new node is added by default. This reference creation
 *        can be avoided by setting S2OPC_NODE_ADD_INVERSE_TYPEDEF=0 at compile time.
 *
 * \note: The uniqueness of the BrowseName among the parent's references of the added node is checked by default.
 *        This check may be avoided by setting S2OPC_NODE_DISABLE_CHECK_UNIQUENESS_BROWSENAME=1 at compile time.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_AddMethodNode(SOPC_AddressSpaceAccess* addSpaceAccess,
                                                      const SOPC_ExpandedNodeId* parentNodeId,
                                                      const SOPC_NodeId* refToParentTypeId,
                                                      const SOPC_NodeId* newNodeId,
                                                      const SOPC_QualifiedName* browseName,
                                                      const OpcUa_MethodAttributes* metAttributes);

/**
 * @brief Translate one browse path to a NodeId.
 *
 * @param addSpaceAccess    The AddressSpace Access used for TranslateBrowsePath operation.
 * @param startingNode      The startingNode is the nodeId of the starting Node for the browse path.
 *                          It should not be NULL otherwise OpcUa_BadInvalidArgument is returned.
 * @param relativePath      \p relativePath is the path to follow from the startingNode.
 *                          The elements in the relativePath shall have a targetName specified.
 *                          The elements in the relativePath shall have a referenceTypeId specified.
 *                          Only elements in the address space can be fetch.
 *                          If one of the target nodes is in a remote server OpcUa_BadNoMatch is returned.
 *                          It should not be NULL otherwise OpcUa_BadInvalidArgument is returned.
 * @param[out] targetId     \p targetId is the identifier of the target for the relativePath from the startingNode.
 *                          The pointed \p targetId SHALL NOT be modified nor deallocated.
 * @return SOPC_GoodGenericStatus in case of success, otherwise :
 *         - OpcUa_BadInvalidArgument: if provided parameters are invalid (NULL)
 *         - OpcUa_BadNodeIdUnknown \p startingNode is not found.
 *         - OpcUa_BadNoMatch one of the target in the relative path is not found
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_TranslateBrowsePath(const SOPC_AddressSpaceAccess* addSpaceAccess,
                                                            const SOPC_NodeId* startingNode,
                                                            const OpcUa_RelativePath* relativePath,
                                                            const SOPC_NodeId** targetId);
/**
 * @brief Browse a node and retrieve an array of reference descriptions.
 *
 * @param addSpaceAccess        The addressSpace access used to browse
 * @param nodeId                The nodeId of the node to browse.
 * @param browseDirection       The browse direction to use \p browseDirection shall be in range of
 *                              ::OpcUa_BrowseDirection.
 * @param referenceTypeId       The nodeId of the reference type to follow. if referenceTypeId is NULL,
 *                              then all references will be returned without filter
 * @param includeSubtypes       Indicates whether subtypes of the referenceType should be included in the browse.
 * @param nodeClassMask         Specifies the expected nodeClasses for the targetNodes.
 *                              Only return Reference of this class type. If OpcUa_NodeClass_Unspecified is provided,
 *                              then no filter is applied and all references are returned, whatever their class.
 *                              Remote Nodes with unknown class are never filtered out by this filter.
 * @param resultMask            Specifies the field in the referenceDescription structure that should be returned.
 *                              Note that:
 *                               - fields in references related to unset bits in \p resultMask will not
 *                                 be set and remain in their default value (e.g IsForward = false).
 *                               - 'NodeId' field in references is not maskable and will always be returned.
 *                               - (Limitation): The returned 'DisplayName' for remote Nodes may be empty if this
 *                                 value is not present in the AddressSpace at call time.
 * @param[out] references       The array of references that meet the criteria specified above.
 *                              The pointer shall not be NULL.
 *                              Returned values are allocated and it is responsibility of the caller to free this
 *                              memory calling
 * @code
 *     SOPC_Clear_Array(&nbOfReferences, (void**) &references, sizeof(*references), OpcUa_ReferenceDescription_Clear);
 *     SOPC_Free(references);
 * @endcode
 * @param[out] noOfReferences   Number Of referenceDescription returned.
 *                              The pointer shall not be NULL.
 * @return SOPC_GoodGenericStatus in case of success, otherwise:
 *          - OpcUa_BadInvalidArgument : if provided parameters are invalid (NULL) or unsupported attribute
 *                                       for the requested class.
 *          - OpcUa_BadNodeIdUnknown : \p nodeId is not found
 *          - OpcUa_BadReferenceTypeIdInvalid : \p referenceTypeId does not refer to a valid reference type node.
 *          - OpcUa_BadBrowseDirectionInvalid : if \p browseDirection is invalid.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_BrowseNode(const SOPC_AddressSpaceAccess* addSpaceAccess,
                                                   const SOPC_NodeId* nodeId,
                                                   const OpcUa_BrowseDirection browseDirection,
                                                   const SOPC_NodeId* referenceTypeId,
                                                   const bool includeSubtypes,
                                                   const OpcUa_NodeClass nodeClassMask,
                                                   const OpcUa_BrowseResultMask resultMask,
                                                   OpcUa_ReferenceDescription** references,
                                                   int32_t* noOfReferences);

/**
 * @brief Delete a node from the address space.
 *
 * @param addSpaceAccess             The AddressSpace Access to use for the operation.
 * @param nodeIdToDelete             The nodeId of the node to delete.
 * @param deleteTargetReferences     Flag indicating if the references with TargetNode = nodeToDelete
 *                                   need to be deleted.
 * @param deleteChildNodes           Flag indicating if orphans child nodes of nodeToDelete
 *                                   need to be deleted.
 * @return  - SOPC_GoodGenericStatus in case of success and b_deleteTargetReferences = FALSE,
 *          - OpcUa_UncertainReferenceNotDeleted in case of success and b_deleteTargetReferencesotherwise = TRUE,
 *          - OpcUa_BadInvalidArgument if bad parameter,
 *          - OpcUa_BadNodeIdUnknown \p nodeToDelete is not found.
 */
SOPC_StatusCode SOPC_AddressSpaceAccess_DeleteNode(const SOPC_AddressSpaceAccess* addSpaceAccess,
                                                   const SOPC_NodeId* nodeIdToDelete,
                                                   bool deleteTargetReferences,
                                                   bool deleteChildNodes);

#endif /* SOPC_ADDRESS_SPACE_ACCESS_H_ */
