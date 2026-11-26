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

MACHINE
    address_space_bs

SEES
    constants,
    constants_statuscodes_bs,
    data_value_pointer_bs

DEFINITIONS
    d_variables ==
        s_Node,

        a_NodeId,
        a_NodeClass,
        a_BrowseName,
        a_DisplayName,
        a_Value,
        a_Value_StatusCode,
        a_Value_SourceTimestamp,
        a_IsAbstract,
        a_EventNotifier,
        a_DataType,
        a_ValueRank,
        a_ArrayDimensions,
        a_AccessLevel,
        a_AccessLevelEx,
        a_UserAccessLevel,
        a_Historizing,
        a_Executable,
        a_UserExecutable,
        a_DataTypeDefinition,
        a_ContainsNoLoops,
        a_Symmetric,

        /* Optional attributes */
        a_RolePermissions,

        Ref_HasTypeDefinition,

        Reference_SourceNode,
        Reference_ReferenceType,
        Reference_TargetNode,
        Reference_IsForward,

        Node_RefIndexEnd,
        RefIndex_Reference,

        IsRangeDefined, /* <=> range string != NULL */
        IsValid_VariantIndex, /* Valid (or none) index range value for Variant */
        HasRange_VariantIndex, /* Valid index range but has no range in  Variant */
        IsMatching_VariantIndex, /* TRUE if the written Variant matches the index range of the node Variant, or without index range */

        /* LocalizedText supported locales */
        IsSupportedLocales_Variant,

        NodeAttributesType,

        ParentNode,
        IsParentChildRefTypeSuitable,
        IsTypeDefSuitable
    ;

    d_inv ==
    (
        /* Address Space nodes */
        s_Node <: t_Node &

        /* Attributes */
        a_NodeId      : s_Node >-> t_NodeId        &
        a_NodeClass   : s_Node --> t_NodeClass     &
        a_BrowseName  : s_Node --> t_QualifiedName &
        a_DisplayName : s_Node --> t_LocalizedText &

        /* Optional attributes */
        a_RolePermissions : s_Node +-> t_RolePermissionTypes &

        a_Value       : s_Node +-> t_Variant   &
        dom(a_NodeClass|>{e_ncl_Variable}) <: dom(a_Value) & /* All Variable have value but not all VariableType */
        dom(a_Value) <: dom(a_NodeClass|>{e_ncl_Variable, e_ncl_VariableType}) &

        /* + Value attribute meta-data */
        a_Value_StatusCode : s_Node +-> t_RawStatusCode &
        dom(a_Value_StatusCode) = dom(a_NodeClass|>{e_ncl_Variable}) &
        a_Value_SourceTimestamp : s_Node +-> t_Timestamp &
        dom(a_Value_SourceTimestamp) = dom(a_NodeClass|>{e_ncl_Variable}) &

        a_IsAbstract : s_Node +-> BOOL &
        dom(a_IsAbstract) = dom(a_NodeClass|>{e_ncl_ObjectType, e_ncl_VariableType, e_ncl_ReferenceType, e_ncl_DataType}) &

        a_EventNotifier : s_Node +-> t_Byte &
        dom(a_EventNotifier) = dom(a_NodeClass|>{e_ncl_Object, e_ncl_View}) &

        a_DataType : s_Node +-> t_NodeId &
        dom(a_DataType) = dom(a_NodeClass|>{e_ncl_Variable, e_ncl_VariableType}) &

        a_ValueRank : s_Node +-> t_ValueRank &
        dom(a_ValueRank) = dom(a_NodeClass|>{e_ncl_Variable, e_ncl_VariableType}) &

        a_ArrayDimensions : s_Node +-> t_ArrayDimensions &
        dom(a_ArrayDimensions) = dom(a_NodeClass|>{e_ncl_Variable, e_ncl_VariableType}) &

        a_AccessLevel : s_Node +-> t_access_level &
        dom(a_AccessLevel) = dom(a_NodeClass|>{e_ncl_Variable}) &

        a_AccessLevelEx : s_Node +-> t_access_level_ex &
        dom(a_AccessLevelEx) = dom(a_NodeClass|>{e_ncl_Variable}) &

        a_UserAccessLevel : s_Node +-> t_access_level &
        dom(a_UserAccessLevel) = dom(a_NodeClass|>{e_ncl_Variable}) & /* Dynamic value evaluation depending on authorization of user */

        a_Historizing : s_Node +-> BOOL &
        dom(a_Historizing) = dom(a_NodeClass|>{e_ncl_Variable}) &

        a_Executable : s_Node +-> BOOL &
        dom(a_Executable) = dom(a_NodeClass|>{e_ncl_Method}) &

        a_UserExecutable : s_Node +-> BOOL &
        dom(a_UserExecutable) = dom(a_NodeClass|>{e_ncl_Method}) &

        a_ContainsNoLoops : s_Node +-> BOOL &
        dom(a_ContainsNoLoops) = dom(a_NodeClass|>{e_ncl_View}) &

        a_Symmetric : s_Node +-> BOOL &
        dom(a_Symmetric) = dom(a_NodeClass|>{e_ncl_ReferenceType}) &

        a_DataTypeDefinition : s_Node +-> t_DataTypeDefinition_i &
        dom(a_DataTypeDefinition) = dom(a_NodeClass|>{e_ncl_DataType}) &

        Ref_HasTypeDefinition : s_Node +-> t_ExpandedNodeId &

        Reference_SourceNode    : t_Reference +-> t_NodeId         &
        Reference_ReferenceType : t_Reference +-> t_NodeId         &
        Reference_TargetNode    : t_Reference +-> t_ExpandedNodeId &
        Reference_IsForward     : t_Reference +-> BOOL             &

        Node_RefIndexEnd        : s_Node     +-> t_RefIndex  &
        RefIndex_Reference      : s_Node * t_RefIndex >+> t_Reference &

        IsRangeDefined : t_IndexRange_i --> BOOL &
        IsValid_VariantIndex : t_Variant * t_IndexRange +-> BOOL &
        HasRange_VariantIndex  : t_Variant * t_IndexRange +-> BOOL &
        IsMatching_VariantIndex : t_Variant * t_Variant * t_IndexRange +-> BOOL &

        IsSupportedLocales_Variant : t_Variant * t_LocaleIds --> BOOL &

        /* Relation used to check nodes attributes are well typed regarding the NodeClass */
        NodeAttributesType : t_NodeAttributes --> t_NodeClass &

        ParentNode : s_Node +-> s_Node &
        IsParentChildRefTypeSuitable : t_NodeClass * t_NodeId * t_NodeId +-> BOOL & /* child class, reference type, parent */
        IsTypeDefSuitable : t_NodeClass * t_NodeId +-> BOOL /* node class, type definition node id */
    );

    d_init ==
        d_inv

ABSTRACT_VARIABLES
    ConstantAddressSpace, /* In constant address space only Value attribute might be modified, no node can be added / removed */
    d_variables

INVARIANT
    ConstantAddressSpace : BOOL &
    d_inv

INITIALISATION
    ConstantAddressSpace :: BOOL ||
    /* This is where the Address Space is filled */
    d_variables :( d_init )

OPERATIONS

    /* Needs UNINIT to deallocate address space access */
    address_space_bs_UNINITIALISATION =
    BEGIN
        ConstantAddressSpace :: BOOL ||
        d_variables :( d_init )
    END
    ;

    bres <-- is_AddressSpace_constant =
    BEGIN
        bres := ConstantAddressSpace
    END
    ;

    bres <-- is_NodeId_equal(nid1, nid2) =
    PRE
        nid1 : t_NodeId_i &
        nid1 : t_NodeId &
        nid2 : t_NodeId_i &
        nid2 : t_NodeId
    THEN
        bres := bool(nid1 = nid2)
    END
    ;

    bres, newNid <-- gen_fresh_NodeId =
    BEGIN
        bres, newNid :(
            bres : BOOL &
            newNid : t_NodeId_i &
            (bres = TRUE =>
                 newNid : t_NodeId &
                 newNid /: ran(a_NodeId) &
                 (1 = cast_t_NamespaceIdx~(conv_NodeId_NamespaceIdx(newNid)))
            ) &
            (bres = FALSE =>
                newNid = c_NodeId_indet))
    END
    ;

    /* a_NodeId~ */
    nid_valid, node <-- readall_AddressSpace_Node(nid) =
    PRE
        nid : t_NodeId_i
    THEN
        IF nid : ran(a_NodeId) THEN
            nid_valid := TRUE ||
            node :( node : t_Node_i & node|->nid : a_NodeId )
        ELSE
            nid_valid := FALSE ||
            node := c_Node_indet
        END
    END
    ;

    /* IMPORTANT NOTE: returned RolePermission variant is a singleton that shall not be stored */
    sc, rolePermissions <-- read_AddressSpace_RolePermissions(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node
    THEN
        sc,
        rolePermissions : (sc : t_StatusCode_i &
                           rolePermissions : t_RolePermissionTypes_i &
                           (sc = e_sc_ok & p_node : dom(a_RolePermissions) => rolePermissions = a_RolePermissions(p_node)) &
                           (sc = e_sc_ok & p_node /: dom(a_RolePermissions) => rolePermissions = c_RolePermissionTypes_indet) &
                           (sc /= e_sc_ok => rolePermissions = c_RolePermissionTypes_indet))
    END
    ;

    sc, variant <-- read_AddressSpace_AccessLevel_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_AccessLevel)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
              sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_AccessLevel_Variant(a_AccessLevel(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_AccessLevelEx_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_AccessLevelEx)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
              sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_AccessLevelEx_Variant(a_AccessLevelEx(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant <-- read_AddressSpace_BrowseName_value(p_node, p_deepCopy) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_BrowseName) &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_QualifiedName_Variant(a_BrowseName(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_ContainsNoLoops_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_ContainsNoLoops)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Boolean_Variant(a_ContainsNoLoops(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant <-- read_AddressSpace_DataType_value(p_node, p_deepCopy) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_DataType)  &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_NodeId_Variant(a_DataType(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant <-- read_AddressSpace_DisplayName_value(p_locales, p_node, p_deepCopy) =
    PRE
        p_locales : t_LocaleIds_i &
        p_locales : t_LocaleIds   &
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_DisplayName) &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_LocalizedText_Variant(a_DisplayName(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_EventNotifier_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_EventNotifier)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Byte_Variant(a_EventNotifier(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_Executable_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_Executable)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Boolean_Variant(a_Executable(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_Historizing_value(p_node) =
    PRE
        p_node : t_Node_i          &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_Historizing)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Boolean_Variant(a_Historizing(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_IsAbstract_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom((a_IsAbstract))
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Boolean_Variant(a_IsAbstract(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_NodeClass_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_NodeClass_Variant(a_NodeClass(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant <-- read_AddressSpace_NodeId_value(p_node, p_deepCopy) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_NodeId_Variant(a_NodeId(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_Symmetric_value(p_node) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_Symmetric)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
              sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Boolean_Variant(a_Symmetric(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_UserAccessLevel_value(p_node, p_is_user_read_auth, p_is_user_write_auth, p_is_user_hist_read_auth) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_UserAccessLevel) &
        p_node : dom(a_AccessLevel) & /* AccessLevel used to generate value */
        p_is_user_read_auth : BOOL &
        p_is_user_write_auth : BOOL &
        p_is_user_hist_read_auth : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
              sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_AccessLevel_Variant(a_UserAccessLevel(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    sc, variant <-- read_AddressSpace_UserExecutable_value(p_node, p_is_user_executable_auth) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_UserExecutable) &
        p_is_user_executable_auth : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
              sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_Boolean_Variant(a_UserExecutable(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant <-- read_AddressSpace_DataTypeDefinition_value(p_node, p_deepCopy) =
    PRE
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_DataTypeDefinition) &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc := e_sc_bad_out_of_memory
        OR
            IF a_DataTypeDefinition(p_node) : t_DataTypeDefinition THEN
                variant :(variant : t_Variant_i & variant = conv_DataTypeDefinition_Variant(a_DataTypeDefinition(p_node))) ||
                sc := e_sc_ok
            ELSE
                variant := c_Variant_indet ||
                sc := e_sc_bad_attribute_id_invalid
            END
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant, val_sc, val_ts_src <-- read_AddressSpace_Value_value(p_locales, p_node, index_range, p_deepCopy) =
    PRE
        p_locales : t_LocaleIds_i &
        p_locales : t_LocaleIds   &
        p_node : t_Node_i         &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_Value) &
        index_range : t_IndexRange_i &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            val_sc := c_RawStatusCode_BadInvalidState ||
            val_ts_src := c_Timestamp_null ||
            sc := e_sc_bad_out_of_memory
        OR
            IF IsValid_VariantIndex(a_Value(p_node) |-> index_range) = TRUE &
                HasRange_VariantIndex(a_Value(p_node) |-> index_range) = TRUE
            THEN
                variant :(variant : t_Variant_i & variant = a_Value(p_node)) ||
                sc := e_sc_ok ||
                IF a_NodeClass(p_node) = e_ncl_Variable THEN
                    val_sc := a_Value_StatusCode(p_node) ||
                    val_ts_src := a_Value_SourceTimestamp(p_node)
                ELSE
                    /* VariableType */
                    val_sc := c_RawStatusCode_Good ||
                    val_ts_src := c_Timestamp_null
                END
            ELSIF IsValid_VariantIndex(a_Value(p_node) |-> index_range) = FALSE
            THEN
                variant := c_Variant_indet ||
                val_sc := c_RawStatusCode_BadInvalidState ||
                val_ts_src := c_Timestamp_null ||
                sc := e_sc_bad_index_range_invalid
            ELSE
                variant := c_Variant_indet ||
                val_sc := c_RawStatusCode_BadInvalidState ||
                val_ts_src := c_Timestamp_null ||
                sc := e_sc_bad_index_range_no_data
            END
        END
    END
    ;

    /* Raw node value access without locale nor index range: to be used for DataChange evaluation in subscription
     * Important note: variant is a shallow copy and its usage scope shall be limited to the current S2OPC event treatment execution.
     */
    sc, variant, val_sc, val_ts_src <-- read_AddressSpace_Raw_Node_Value_value(p_node, p_nid, p_aid) =
    PRE
        p_node : t_Node_i &
        p_node : t_Node &
        p_nid : t_NodeId_i &
        p_nid : t_NodeId &
        p_nid = a_NodeId(p_node) &
        p_aid : t_AttributeId_i &
        p_aid = e_aid_Value &
        p_node : dom(a_Value) &
        /* Read must be authorized */
        conv_AccessLevel_CurrentRead(a_AccessLevel(p_node)) = TRUE
    THEN
        CHOICE
            variant := c_ReadOnlyVariant_indet ||
            val_sc := c_RawStatusCode_BadInvalidState ||
            val_ts_src := c_Timestamp_null ||
            sc := e_sc_bad_out_of_memory
        OR
            variant :(variant : t_ReadOnlyVariant_i & variant = conv_Variant_ReadOnly(a_Value(p_node))) ||
            sc := e_sc_ok ||
            IF a_NodeClass(p_node) = e_ncl_Variable THEN
                val_sc := a_Value_StatusCode(p_node) ||
                val_ts_src := a_Value_SourceTimestamp(p_node)
            ELSE
                /* VariableType */
                val_sc := c_RawStatusCode_Good ||
                val_ts_src := c_Timestamp_null
            END
        END
    END
    ;

    sc, variant <-- read_AddressSpace_ValueRank_value(p_node) =
    PRE
        p_node : t_Node_i          &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_ValueRank)
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_ValueRank_Variant(a_ValueRank(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    // Note: p_deepCopy = FALSE => variant is a shallow copy and usage shall be limited to the current S2OPC event treatment execution.
    sc, variant <-- read_AddressSpace_ArrayDimensions_value(p_node, p_deepCopy) =
    PRE
        p_node : t_Node_i          &
        p_node : s_Node           &
        p_node : dom(a_NodeId)    &
        p_node : dom(a_NodeClass) &
        p_node : dom(a_ArrayDimensions) &
        p_deepCopy : BOOL
    THEN
        CHOICE
            variant := c_Variant_indet ||
            sc
            :(sc : t_StatusCode_i &
                sc = e_sc_bad_out_of_memory)
        OR
            variant :(variant : t_Variant_i & variant = conv_ArrayDimensions_Variant(a_ArrayDimensions(p_node))) ||
            sc := e_sc_ok
        END
    END
    ;

    /* a_Value, setter */
    serviceStatusCode, prev_dataValue <-- set_Value(p_user, p_locales, node, variant, toConvert, index_range) =
    PRE
        p_user : t_user_i   &
        p_user : t_user     &
        p_locales : t_LocaleIds_i &
        p_locales : t_LocaleIds   &
        node  : t_Node_i    &
        node  : s_Node      &
        a_NodeClass(node) = e_ncl_Variable &
        node : dom(a_Value) &
        node : dom(a_Value_StatusCode) &
        variant : t_Variant_i &
        variant : t_Variant   &
        toConvert : BOOL & /* Variant need conversion */
        index_range : t_IndexRange_i
    THEN
        CHOICE
            IF IsValid_VariantIndex(variant |-> index_range) = TRUE &
                HasRange_VariantIndex(variant |-> index_range) = TRUE &
                IsMatching_VariantIndex(a_Value(node) |-> variant |-> index_range) = TRUE &
                IsSupportedLocales_Variant(variant |-> p_locales) = TRUE
            THEN
                serviceStatusCode := e_sc_ok ||
                prev_dataValue :(prev_dataValue : t_DataValue_i &
                                 prev_dataValue : t_DataValue &
                                 DataValue_Variant(prev_dataValue) = a_Value(node) &
                                 DataValue_StatusCode(prev_dataValue) = a_Value_StatusCode(node) &
                                 DataValue_SourceTimestamp(prev_dataValue) = a_Value_SourceTimestamp(node)) ||
                a_Value(node) := variant
            ELSIF IsValid_VariantIndex(variant |-> index_range) = FALSE
            THEN
                serviceStatusCode := e_sc_bad_index_range_invalid ||
                prev_dataValue := c_DataValue_indet
            ELSIF HasRange_VariantIndex(variant |-> index_range) = FALSE
            THEN
                serviceStatusCode := e_sc_bad_index_range_no_data ||
                prev_dataValue := c_DataValue_indet
            ELSIF IsMatching_VariantIndex(a_Value(node) |-> variant |-> index_range) = FALSE
            THEN
                serviceStatusCode := e_sc_bad_index_range_data_mismatch ||
                prev_dataValue := c_DataValue_indet
            ELSE
                serviceStatusCode := e_sc_bad_locale_not_supported ||
                prev_dataValue := c_DataValue_indet
            END
        OR
            serviceStatusCode
            :(serviceStatusCode : t_StatusCode_i &
              serviceStatusCode = e_sc_bad_out_of_memory) ||
            prev_dataValue := c_DataValue_indet
        END
    END
    ;

    set_Value_StatusCode(p_user, p_node, p_sc) =
    PRE
        p_user : t_user_i   &
        p_user : t_user     &
        p_node  : t_Node_i    &
        p_node  : s_Node      &
        p_node : dom(a_Value_StatusCode) &
        p_sc : t_RawStatusCode
    THEN
        a_Value_StatusCode(p_node) := p_sc
    END
    ;

    set_Value_SourceTimestamp(p_user, p_node, p_ts) =
    PRE
        p_user : t_user_i   &
        p_user : t_user     &
        p_node  : t_Node_i    &
        p_node  : s_Node      &
        p_node : dom(a_Value_StatusCode) &
        p_ts : t_Timestamp
    THEN
        a_Value_SourceTimestamp(p_node) := p_ts
    END
    ;

    /* a_Value_StatusCode */
    sc <-- get_Value_StatusCode(p_user, node) =
    PRE
        p_user : t_user_i &
        p_user : t_user   &
        node : t_Node_i &
        node : s_Node   &
        node : dom(a_Value_StatusCode)
    THEN
        sc := a_Value_StatusCode(node)
    END
    ;

    read_AddressSpace_clear_value(val) =
    PRE
        val : t_Variant_i
    THEN
        skip
    END
    ;

    /* Frees a value previously malloced with read_AddressSpace_Attribute_value */
    read_AddressSpace_free_variant(val) =
    PRE
        val : t_Variant_i
    THEN
        skip
    END
    ;

    /* Frees a value previously malloced with set_Value */
    write_AddressSpace_free_dataValue(data) =
    PRE
        data : t_DataValue_i
    THEN
        skip
    END
    ;

    p_browse_name <-- get_BrowseName(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(a_BrowseName)
    THEN
        p_browse_name :(p_browse_name : t_QualifiedName_i &
                        p_browse_name = a_BrowseName(p_node))
    END
    ;

    p_display_name <-- get_DisplayName(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(a_DisplayName)
    THEN
        p_display_name :(p_display_name : t_LocalizedText_i &
                         p_display_name = a_DisplayName(p_node))
    END
    ;

    p_node_class <-- get_NodeClass(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(a_NodeClass)
    THEN
        p_node_class :(p_node_class : t_NodeClass_i &
                       p_node_class = a_NodeClass(p_node))
    END
    ;

    p_data_type <-- get_DataType(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(a_DataType)
    THEN
        p_data_type :(p_data_type : t_NodeId_i &
                      p_data_type = a_DataType(p_node))
    END
    ;

    p_value_rank <-- get_ValueRank(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(a_ValueRank)
    THEN
        p_value_rank :(p_value_rank = a_ValueRank(p_node))
    END
    ;

    p_access_level <-- get_AccessLevel(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(a_AccessLevel)
    THEN
        p_access_level :(p_access_level : t_access_level &
                         p_access_level = a_AccessLevel(p_node))
    END
    ;

    p_bool <-- get_Executable(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : dom(a_Executable)
    THEN
        p_bool := a_Executable(p_node)
    END
    ;

    p_byte <-- get_EventNotifier(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : dom(a_EventNotifier)
    THEN
        p_byte := a_EventNotifier(p_node)
    END
    ;

    p_type_def <-- get_TypeDefinition(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node   &
        p_node : dom(Ref_HasTypeDefinition)
    THEN
        p_type_def :(p_type_def : t_ExpandedNodeId_i &
                     p_type_def = Ref_HasTypeDefinition(p_node))
    END
    ;

    p_RefType <-- get_Reference_ReferenceType(p_ref) =
    PRE
        p_ref : t_Reference_i &
        p_ref : t_Reference
    THEN
        p_RefType
        :(  p_RefType : t_NodeId_i &
            p_RefType = Reference_ReferenceType(p_ref)
         )
    END
    ;

    p_TargetNode <-- get_Reference_TargetNode(p_ref) =
    PRE
        p_ref : t_Reference_i &
        p_ref : t_Reference
    THEN
        p_TargetNode
        :(
            p_TargetNode : t_ExpandedNodeId_i &
            p_TargetNode = Reference_TargetNode(p_ref)
         )
    END
    ;

    p_IsForward <-- get_Reference_IsForward(p_ref) =
    PRE
        p_ref : t_Reference_i &
        p_ref : t_Reference
    THEN
        p_IsForward := Reference_IsForward(p_ref)
    END
    ;

    p_ref_index <-- get_Node_RefIndexEnd(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : t_Node
    THEN
        /* Valid indexes > 0 */
        p_ref_index :(
            p_ref_index : NAT &
            p_ref_index = Node_RefIndexEnd(p_node)
        )
    END
    ;

    p_ref <-- get_RefIndex_Reference(p_node, p_ref_index) =
    PRE
        p_node : t_Node_i &
        p_node : s_Node &
        p_ref_index : NAT &
        p_ref_index : t_RefIndex &
        Node_RefIndexEnd(p_node) >= p_ref_index
    THEN
        p_ref :(p_ref : t_Reference_i &
                p_ref = RefIndex_Reference(p_node |-> p_ref_index))
    END
    ;

    bres <-- is_IndexRangeDefined(p_index_range) =
    PRE
        p_index_range : t_IndexRange_i
    THEN
        bres := IsRangeDefined(p_index_range)
    END
    ;

    p_input_arg <-- get_InputArguments(p_node) =
    PRE
        p_node : t_Node_i &
        p_node : dom(a_NodeClass) &
        a_NodeClass(p_node) = e_ncl_Method
    THEN
        p_input_arg :: t_Variant_i
    END
    ;

    p_valueRank <-- get_conv_Variant_ValueRank(p_variant) =
    PRE
        p_variant : t_Variant_i &
        p_variant : t_Variant
    THEN
        p_valueRank :( p_valueRank : t_ValueRank & p_valueRank : t_ConcreteValueRank )
    END
    ;

    /* Provide the NodeId DataType matching the variant content
       WARNING: RESULT SHALL ONLY BE USED LOCALLY AND IS CONST => NO DEALLOCATION */
    p_type <-- get_conv_Variant_Type(p_variant) =
    PRE
        p_variant : t_Variant_i &
        p_variant : t_Variant
    THEN
        p_type :: t_NodeId_i
    END
    ;

    /* Method Call operation */
    p_rawStatusCode, p_nb_out, p_out_arguments <-- exec_callMethod(p_endpoint_config_idx, p_call_method_pointer) =
    PRE
        p_endpoint_config_idx : t_endpoint_config_idx_i &
        p_endpoint_config_idx : t_endpoint_config_idx &
        p_call_method_pointer : t_CallMethodPointer_i &
        p_call_method_pointer : t_CallMethodPointer
    THEN
        d_variables, /* Any address space change is possible */
        p_rawStatusCode,
        p_nb_out,
        p_out_arguments
        :(
            d_inv &
            p_rawStatusCode : t_RawStatusCode &
            p_nb_out : NAT &
            p_out_arguments : t_ArgumentsPointer_i &
            (p_rawStatusCode /= c_RawStatusCode_Good =>
                p_nb_out = 0 &
                p_out_arguments = c_ArgumentsPointer_indet
            ) &
            ((p_rawStatusCode = c_RawStatusCode_Good or
              p_rawStatusCode = c_RawStatusCode_GoodMask or
              p_rawStatusCode = c_RawStatusCode_UncertainMask) =>
                (p_nb_out > 0 =>
                 p_out_arguments : t_ArgumentsPointer)
            )
        )
    END
    ;

    /* Node Management operations */
    bres <-- addNode_check_valid_node_attributes_type(p_nodeClass, p_nodeAttributes) =
    PRE
        p_nodeClass : t_NodeClass_i &
        p_nodeClass : t_NodeClass   &
        p_nodeAttributes : t_NodeAttributes_i &
        p_nodeAttributes : t_NodeAttributes
    THEN
        bres := bool(NodeAttributesType(p_nodeAttributes) = p_nodeClass)
    END
    ;

    sc_addnode <-- addNode_AddressSpace_Variable(p_local, p_parentNid, p_refTypeId, p_newNodeId, p_browseName, p_nodeClass, p_nodeAttributes, p_typeDefId) =
    PRE
        p_local : BOOL &
        p_parentNid : t_ExpandedNodeId_i &
        p_parentNid : dom(conv_ExpandedNodeId_NodeId) &
        conv_ExpandedNodeId_NodeId(p_parentNid) : ran(a_NodeId) &
        p_refTypeId : t_NodeId_i &
        p_refTypeId : t_NodeId &
        p_newNodeId : t_NodeId_i &
        p_newNodeId : t_NodeId &
        p_newNodeId /: ran(a_NodeId) &
        p_browseName : t_QualifiedName_i &
        p_browseName : t_QualifiedName &
        p_nodeClass : t_NodeClass_i &
        p_nodeClass = e_ncl_Variable &
        p_nodeAttributes : t_NodeAttributes_i &
        p_nodeAttributes : t_NodeAttributes &
        NodeAttributesType(p_nodeAttributes) = e_ncl_Variable &
        p_typeDefId : t_ExpandedNodeId_i &
        p_typeDefId : t_ExpandedNodeId &
        p_typeDefId : dom(conv_ExpandedNodeId_NodeId) &
        conv_ExpandedNodeId_NodeId(p_typeDefId) : ran(a_NodeId)
    THEN
        sc_addnode,

        s_Node,
        a_NodeId,
        a_NodeClass,
        a_BrowseName,
        a_DisplayName,
        a_Value,
        a_Value_StatusCode,
        a_Value_SourceTimestamp,
        a_DataType,
        a_ValueRank,
        a_ArrayDimensions,
        a_AccessLevel,
        a_UserAccessLevel,
        a_Historizing,
        Ref_HasTypeDefinition,
        Reference_SourceNode,
        Reference_ReferenceType,
        Reference_TargetNode,
        Reference_IsForward,
        Node_RefIndexEnd,
        RefIndex_Reference,
        ParentNode
        :(
            sc_addnode : t_StatusCode_i &
            sc_addnode : {e_sc_ok,
                          e_sc_uncertain_generic_mask, /* root node created but (partial) failure for creating whole hierarchy from TypeDefinition */
                          e_sc_bad_node_attributes_invalid, e_sc_bad_out_of_memory, e_sc_bad_browse_name_duplicated,
                          e_sc_bad_reference_not_allowed, e_sc_bad_type_definition_invalid} &
            s_Node <: t_Node &

            /* Attributes */
            a_NodeId      : s_Node >-> t_NodeId        &
            a_NodeClass   : s_Node --> t_NodeClass     &
            a_BrowseName  : s_Node --> t_QualifiedName &
            a_DisplayName : s_Node --> t_LocalizedText &
            a_Value       : s_Node +-> t_Variant   &
            a_Value_StatusCode : s_Node +-> t_RawStatusCode &
            a_Value_SourceTimestamp : s_Node +-> t_Timestamp &
            a_DataType : s_Node +-> t_NodeId &
            a_ValueRank : s_Node +-> t_ValueRank &
            a_ArrayDimensions : s_Node +-> t_ArrayDimensions &
            a_AccessLevel : s_Node +-> t_access_level &
            a_UserAccessLevel : s_Node +-> t_access_level &
            a_Historizing : s_Node +-> BOOL &

            Ref_HasTypeDefinition : s_Node +-> t_ExpandedNodeId &

            Reference_SourceNode    : t_Reference +-> t_NodeId         &
            Reference_ReferenceType : t_Reference +-> t_NodeId         &
            Reference_TargetNode    : t_Reference +-> t_ExpandedNodeId &
            Reference_IsForward     : t_Reference +-> BOOL             &

            Node_RefIndexEnd        : s_Node     +-> t_RefIndex  &
            RefIndex_Reference      : s_Node * t_RefIndex +-> t_Reference &

            (sc_addnode = e_sc_ok or sc_addnode = e_sc_uncertain_generic_mask =>
                /* We use inclusion since adding 1 node might lead to add several nodes */
                Ref_HasTypeDefinition$0 <: Ref_HasTypeDefinition &

                Node_RefIndexEnd$0        <: Node_RefIndexEnd &
                RefIndex_Reference$0      <: RefIndex_Reference &
                ParentNode$0 <: ParentNode &
                /* Minimal added references is 2 references for parent / child relationship */
                #(l_node, l_refIndex, l_ref, l_parentNode, l_refParentIndex, l_refParent).(
                    (l_node : s_Node & l_node /: s_Node$0 &
                        s_Node = s_Node$0 \/ {l_node}  &
                        l_refIndex : t_RefIndex &
                        l_ref = RefIndex_Reference(l_node |-> l_refIndex) & l_ref /: ran(RefIndex_Reference$0) &
                        l_ref /: dom(Reference_SourceNode$0)    & l_ref : dom(Reference_SourceNode) &
                        l_ref /: dom(Reference_ReferenceType$0) & l_ref : dom(Reference_ReferenceType) &
                        l_ref /: dom(Reference_TargetNode$0)    & l_ref : dom(Reference_TargetNode) &
                        l_ref /: dom(Reference_IsForward$0)     & l_ref : dom(Reference_IsForward)) &
                    (
                        a_NodeId = a_NodeId$0 \/ {(l_node |-> p_newNodeId)} &
                        a_NodeClass = a_NodeClass$0 \/ {(l_node |-> p_nodeClass)}  &
                        a_BrowseName = a_BrowseName$0 \/ {(l_node |-> p_browseName)} &
                        dom(a_DisplayName) = dom(a_DisplayName$0) \/ {l_node} &
                        dom(a_Value) = dom(a_Value$0) \/ {l_node} &
                        dom(a_Value_StatusCode) = dom(a_Value_StatusCode$0) \/ {l_node} &
                        dom(a_Value_SourceTimestamp) = dom(a_Value_SourceTimestamp$0) \/ {l_node} &
                        dom(a_DataType) = dom(a_DataType$0) \/ {l_node} &
                        dom(a_ValueRank) = dom(a_ValueRank$0) \/ {l_node} &
                        dom(a_ArrayDimensions) = dom(a_ArrayDimensions$0) \/ {l_node} &
                        dom(a_AccessLevel) = dom(a_AccessLevel$0) \/ {l_node} &
                        dom(a_UserAccessLevel) = dom(a_UserAccessLevel$0) \/ {l_node} &
                        dom(a_Historizing) = dom(a_Historizing$0) \/ {l_node} &


                        (l_ref |-> p_newNodeId) : Reference_SourceNode &
                        (l_ref |-> p_refTypeId) : Reference_ReferenceType &
                        (l_ref |-> p_parentNid) : Reference_TargetNode &
                        (l_ref |-> FALSE) : Reference_IsForward
                    ) &
                    (l_parentNode : s_Node$0 & a_NodeId(l_parentNode) = conv_ExpandedNodeId_NodeId(p_parentNid) &
                        l_refParentIndex : t_RefIndex &
                        l_refParent = RefIndex_Reference$0(l_parentNode |-> l_refParentIndex) &
                        l_refParent /: ran(RefIndex_Reference$0) &
                        l_refParent /: dom(Reference_SourceNode$0)    & l_refParent : dom(Reference_SourceNode) &
                        l_refParent /: dom(Reference_ReferenceType$0) & l_refParent : dom(Reference_ReferenceType) &
                        l_refParent /: dom(Reference_TargetNode$0)    & l_refParent : dom(Reference_TargetNode) &
                        l_refParent /: dom(Reference_IsForward$0)     & l_refParent : dom(Reference_IsForward)) &
                    (
                        (l_refParent |-> conv_ExpandedNodeId_NodeId(p_parentNid)) : Reference_SourceNode &
                        (l_refParent |-> p_refTypeId) : Reference_ReferenceType &
                        (l_refParent |-> conv_NodeId_ExpandedNodeId(p_newNodeId)) : Reference_TargetNode &
                        (l_refParent |-> TRUE) : Reference_IsForward
                    ) &
                    ParentNode = {(l_node |-> l_parentNode)} \/ ParentNode$0
                )
            ) &
            (not (sc_addnode = e_sc_ok or sc_addnode = e_sc_uncertain_generic_mask) =>
                s_Node = s_Node$0 &

                /* Attributes */
                a_NodeId = a_NodeId$0 &
                a_NodeClass = a_NodeClass$0 &
                a_BrowseName = a_BrowseName$0 &
                a_DisplayName = a_DisplayName$0 &
                a_Value = a_Value$0 &
                a_Value_StatusCode = a_Value_StatusCode$0 &
                a_Value_SourceTimestamp = a_Value_SourceTimestamp$0 &
                a_DataType = a_DataType$0 &
                a_ValueRank = a_ValueRank$0 &
                a_ArrayDimensions = a_ArrayDimensions$0 &
                a_AccessLevel = a_AccessLevel$0 &
                a_UserAccessLevel = a_UserAccessLevel$0 &
                a_Historizing = a_Historizing$0 &

                Ref_HasTypeDefinition = Ref_HasTypeDefinition$0 &

                Reference_SourceNode    = Reference_SourceNode$0 &
                Reference_ReferenceType = Reference_ReferenceType$0 &
                Reference_TargetNode    = Reference_TargetNode$0 &
                Reference_IsForward     = Reference_IsForward$0 &

                Node_RefIndexEnd        = Node_RefIndexEnd$0 &
                RefIndex_Reference      = RefIndex_Reference$0
            )
        )
    END
    ;

    sc_addnode <-- addNode_AddressSpace_Object(p_local, p_parentNid, p_refTypeId, p_newNodeId, p_browseName, p_nodeClass, p_nodeAttributes, p_typeDefId) =
    PRE
        p_local : BOOL &
        p_parentNid : t_ExpandedNodeId_i &
        p_parentNid : dom(conv_ExpandedNodeId_NodeId) &
        conv_ExpandedNodeId_NodeId(p_parentNid) : ran(a_NodeId) &
        p_refTypeId : t_NodeId_i &
        p_refTypeId : t_NodeId &
        p_newNodeId : t_NodeId_i &
        p_newNodeId : t_NodeId &
        p_newNodeId /: ran(a_NodeId) &
        p_browseName : t_QualifiedName_i &
        p_browseName : t_QualifiedName &
        p_nodeClass : t_NodeClass_i &
        p_nodeClass = e_ncl_Object &
        p_nodeAttributes : t_NodeAttributes_i &
        p_nodeAttributes : t_NodeAttributes &
        NodeAttributesType(p_nodeAttributes) = e_ncl_Object &
        p_typeDefId : t_ExpandedNodeId_i &
        p_typeDefId : t_ExpandedNodeId &
        p_typeDefId : dom(conv_ExpandedNodeId_NodeId) &
        conv_ExpandedNodeId_NodeId(p_typeDefId) : ran(a_NodeId)
    THEN
        sc_addnode,

        s_Node,
        a_NodeId,
        a_NodeClass,
        a_BrowseName,
        a_DisplayName,
        a_EventNotifier,
        Ref_HasTypeDefinition,
        Reference_SourceNode,
        Reference_ReferenceType,
        Reference_TargetNode,
        Reference_IsForward,
        Node_RefIndexEnd,
        RefIndex_Reference,
        ParentNode
        :(
            sc_addnode : t_StatusCode_i &
            sc_addnode : {e_sc_ok,
                          e_sc_uncertain_generic_mask, /* root node created but (partial) failure for creating whole hierarchy from TypeDefinition */
                          e_sc_bad_node_attributes_invalid, e_sc_bad_out_of_memory, e_sc_bad_browse_name_duplicated,
                          e_sc_bad_reference_not_allowed, e_sc_bad_type_definition_invalid} &
            s_Node <: t_Node &

            /* Attributes */
            a_NodeId      : s_Node >-> t_NodeId        &
            a_NodeClass   : s_Node --> t_NodeClass     &
            a_BrowseName  : s_Node --> t_QualifiedName &
            a_DisplayName : s_Node --> t_LocalizedText &
            a_EventNotifier : s_Node +-> t_Byte &

            dom(a_EventNotifier) = dom(a_NodeClass|>{e_ncl_Object, e_ncl_View}) &

            Ref_HasTypeDefinition : s_Node +-> t_ExpandedNodeId &

            Reference_SourceNode    : t_Reference +-> t_NodeId         &
            Reference_ReferenceType : t_Reference +-> t_NodeId         &
            Reference_TargetNode    : t_Reference +-> t_ExpandedNodeId &
            Reference_IsForward     : t_Reference +-> BOOL             &

            Node_RefIndexEnd        : s_Node     +-> t_RefIndex  &
            RefIndex_Reference      : s_Node * t_RefIndex +-> t_Reference &

            (sc_addnode = e_sc_ok or sc_addnode = e_sc_uncertain_generic_mask =>
                /* We use inclusion since adding 1 node might lead to add several nodes */
                Ref_HasTypeDefinition$0 <: Ref_HasTypeDefinition &

                Node_RefIndexEnd$0        <: Node_RefIndexEnd &
                RefIndex_Reference$0      <: RefIndex_Reference &
                ParentNode$0 <: ParentNode &
                /* Minimal added references is 2 references for parent / child relationship */
                #(l_node, l_refIndex, l_ref, l_parentNode, l_refParentIndex, l_refParent).(
                    (l_node : s_Node & l_node /: s_Node$0 &
                        s_Node = s_Node$0 \/ {l_node}  &
                        l_refIndex : t_RefIndex &
                        l_ref = RefIndex_Reference(l_node |-> l_refIndex) & l_ref /: ran(RefIndex_Reference$0) &
                        l_ref /: dom(Reference_SourceNode$0)    & l_ref : dom(Reference_SourceNode) &
                        l_ref /: dom(Reference_ReferenceType$0) & l_ref : dom(Reference_ReferenceType) &
                        l_ref /: dom(Reference_TargetNode$0)    & l_ref : dom(Reference_TargetNode) &
                        l_ref /: dom(Reference_IsForward$0)     & l_ref : dom(Reference_IsForward)) &
                    (
                        a_NodeId = a_NodeId$0 \/ {(l_node |-> p_newNodeId)} &
                        a_NodeClass = a_NodeClass$0 \/ {(l_node |-> p_nodeClass)}  &
                        a_BrowseName = a_BrowseName$0 \/ {(l_node |-> p_browseName)} &
                        dom(a_DisplayName) = dom(a_DisplayName$0) \/ {l_node} &
                        dom(a_EventNotifier) = dom(a_EventNotifier$0) \/ {l_node} &

                        (l_ref |-> p_newNodeId) : Reference_SourceNode &
                        (l_ref |-> p_refTypeId) : Reference_ReferenceType &
                        (l_ref |-> p_parentNid) : Reference_TargetNode &
                        (l_ref |-> FALSE) : Reference_IsForward
                    ) &
                    (l_parentNode : s_Node$0 & a_NodeId(l_parentNode) = conv_ExpandedNodeId_NodeId(p_parentNid) &
                        l_refParentIndex : t_RefIndex &
                        l_refParent = RefIndex_Reference$0(l_parentNode |-> l_refParentIndex) &
                        l_refParent /: ran(RefIndex_Reference$0) &
                        l_refParent /: dom(Reference_SourceNode$0)    & l_refParent : dom(Reference_SourceNode) &
                        l_refParent /: dom(Reference_ReferenceType$0) & l_refParent : dom(Reference_ReferenceType) &
                        l_refParent /: dom(Reference_TargetNode$0)    & l_refParent : dom(Reference_TargetNode) &
                        l_refParent /: dom(Reference_IsForward$0)     & l_refParent : dom(Reference_IsForward)) &
                    (
                        (l_refParent |-> conv_ExpandedNodeId_NodeId(p_parentNid)) : Reference_SourceNode &
                        (l_refParent |-> p_refTypeId) : Reference_ReferenceType &
                        (l_refParent |-> conv_NodeId_ExpandedNodeId(p_newNodeId)) : Reference_TargetNode &
                        (l_refParent |-> TRUE) : Reference_IsForward
                    ) &
                    ParentNode = {(l_node |-> l_parentNode)} \/ ParentNode$0
                )
            ) &
            (not (sc_addnode = e_sc_ok or sc_addnode = e_sc_uncertain_generic_mask) =>
                s_Node = s_Node$0 &

                /* Attributes */
                a_NodeId = a_NodeId$0 &
                a_NodeClass = a_NodeClass$0 &
                a_BrowseName = a_BrowseName$0 &
                a_DisplayName = a_DisplayName$0 &
                a_EventNotifier = a_EventNotifier$0 &

                Ref_HasTypeDefinition = Ref_HasTypeDefinition$0 &

                Reference_SourceNode    = Reference_SourceNode$0 &
                Reference_ReferenceType = Reference_ReferenceType$0 &
                Reference_TargetNode    = Reference_TargetNode$0 &
                Reference_IsForward     = Reference_IsForward$0 &

                Node_RefIndexEnd        = Node_RefIndexEnd$0 &
                RefIndex_Reference      = RefIndex_Reference$0
            )
        )
    END
    ;

    sc_addnode <-- addNode_AddressSpace_Method(p_parentNid, p_refTypeId, p_newNodeId, p_browseName, p_nodeClass, p_nodeAttributes) =
    PRE
        p_parentNid : t_ExpandedNodeId_i &
        p_parentNid : dom(conv_ExpandedNodeId_NodeId) &
        conv_ExpandedNodeId_NodeId(p_parentNid) : ran(a_NodeId) &
        p_refTypeId : t_NodeId_i &
        p_refTypeId : t_NodeId &
        p_newNodeId : t_NodeId_i &
        p_newNodeId : t_NodeId &
        p_newNodeId /: ran(a_NodeId) &
        p_browseName : t_QualifiedName_i &
        p_browseName : t_QualifiedName &
        p_nodeClass : t_NodeClass_i &
        p_nodeClass = e_ncl_Method &
        p_nodeAttributes : t_NodeAttributes_i &
        p_nodeAttributes : t_NodeAttributes &
        NodeAttributesType(p_nodeAttributes) = e_ncl_Method
    THEN
        sc_addnode,

        s_Node,
        a_NodeId,
        a_NodeClass,
        a_BrowseName,
        a_DisplayName,
        a_Executable,
        a_UserExecutable,
        Ref_HasTypeDefinition,
        Reference_SourceNode,
        Reference_ReferenceType,
        Reference_TargetNode,
        Reference_IsForward,
        Node_RefIndexEnd,
        RefIndex_Reference,
        ParentNode
        :(
            sc_addnode : t_StatusCode_i &
            sc_addnode : {e_sc_ok, e_sc_bad_node_attributes_invalid, e_sc_bad_out_of_memory, e_sc_bad_browse_name_duplicated,
                          e_sc_bad_reference_not_allowed, e_sc_bad_type_definition_invalid} &
            s_Node <: t_Node &

            /* Attributes */
            a_NodeId         : s_Node >-> t_NodeId        &
            a_NodeClass      : s_Node --> t_NodeClass     &
            a_BrowseName     : s_Node --> t_QualifiedName &
            a_DisplayName    : s_Node --> t_LocalizedText &
            a_Executable     : s_Node +-> BOOL &
            a_UserExecutable : s_Node +-> BOOL &

            Ref_HasTypeDefinition : s_Node +-> t_ExpandedNodeId &

            Reference_SourceNode    : t_Reference +-> t_NodeId         &
            Reference_ReferenceType : t_Reference +-> t_NodeId         &
            Reference_TargetNode    : t_Reference +-> t_ExpandedNodeId &
            Reference_IsForward     : t_Reference +-> BOOL             &

            Node_RefIndexEnd        : s_Node     +-> t_RefIndex  &
            RefIndex_Reference      : s_Node * t_RefIndex +-> t_Reference &

            (sc_addnode = e_sc_ok =>
                /* We use inclusion since adding 1 node might lead to add several nodes */

                Node_RefIndexEnd$0        <: Node_RefIndexEnd &
                RefIndex_Reference$0      <: RefIndex_Reference &
                ParentNode$0 <: ParentNode &
                /* Minimal added references is 2 references for parent / child relationship */
                #(l_node, l_refIndex, l_ref, l_parentNode, l_refParentIndex, l_refParent).(
                    (l_node : s_Node & l_node /: s_Node$0 &
                        s_Node = s_Node$0 \/ {l_node}  &
                        l_refIndex : t_RefIndex &
                        l_ref = RefIndex_Reference(l_node |-> l_refIndex) & l_ref /: ran(RefIndex_Reference$0) &
                        l_ref /: dom(Reference_SourceNode$0)    & l_ref : dom(Reference_SourceNode) &
                        l_ref /: dom(Reference_ReferenceType$0) & l_ref : dom(Reference_ReferenceType) &
                        l_ref /: dom(Reference_TargetNode$0)    & l_ref : dom(Reference_TargetNode) &
                        l_ref /: dom(Reference_IsForward$0)     & l_ref : dom(Reference_IsForward)) &
                    (
                        a_NodeId = a_NodeId$0 \/ {(l_node |-> p_newNodeId)} &
                        a_NodeClass = a_NodeClass$0 \/ {(l_node |-> p_nodeClass)}  &
                        a_BrowseName = a_BrowseName$0 \/ {(l_node |-> p_browseName)} &
                        dom(a_DisplayName) = dom(a_DisplayName$0) \/ {l_node} &
                        dom(a_Executable) = dom(a_Executable$0) \/ {l_node} &
                        dom(a_UserExecutable) = dom(a_UserExecutable$0) \/ {l_node} &

                        (l_ref |-> p_newNodeId) : Reference_SourceNode &
                        (l_ref |-> p_refTypeId) : Reference_ReferenceType &
                        (l_ref |-> p_parentNid) : Reference_TargetNode &
                        (l_ref |-> FALSE) : Reference_IsForward
                    ) &
                    (l_parentNode : s_Node$0 & a_NodeId(l_parentNode) = conv_ExpandedNodeId_NodeId(p_parentNid) &
                        l_refParentIndex : t_RefIndex &
                        l_refParent = RefIndex_Reference$0(l_parentNode |-> l_refParentIndex) &
                        l_refParent /: ran(RefIndex_Reference$0) &
                        l_refParent /: dom(Reference_SourceNode$0)    & l_refParent : dom(Reference_SourceNode) &
                        l_refParent /: dom(Reference_ReferenceType$0) & l_refParent : dom(Reference_ReferenceType) &
                        l_refParent /: dom(Reference_TargetNode$0)    & l_refParent : dom(Reference_TargetNode) &
                        l_refParent /: dom(Reference_IsForward$0)     & l_refParent : dom(Reference_IsForward)) &
                    (
                        (l_refParent |-> conv_ExpandedNodeId_NodeId(p_parentNid)) : Reference_SourceNode &
                        (l_refParent |-> p_refTypeId) : Reference_ReferenceType &
                        (l_refParent |-> conv_NodeId_ExpandedNodeId(p_newNodeId)) : Reference_TargetNode &
                        (l_refParent |-> TRUE) : Reference_IsForward
                    ) &
                    ParentNode = {(l_node |-> l_parentNode)} \/ ParentNode$0
                )
            ) &
            (not (sc_addnode = e_sc_ok) =>
                s_Node = s_Node$0 &

                /* Attributes */
                a_NodeId = a_NodeId$0 &
                a_NodeClass = a_NodeClass$0 &
                a_BrowseName = a_BrowseName$0 &
                a_DisplayName = a_DisplayName$0 &
                a_Executable = a_Executable$0 &
                a_UserExecutable = a_UserExecutable$0 &

                Ref_HasTypeDefinition = Ref_HasTypeDefinition$0 &

                Reference_SourceNode    = Reference_SourceNode$0 &
                Reference_ReferenceType = Reference_ReferenceType$0 &
                Reference_TargetNode    = Reference_TargetNode$0 &
                Reference_IsForward     = Reference_IsForward$0 &

                Node_RefIndexEnd        = Node_RefIndexEnd$0 &
                RefIndex_Reference      = RefIndex_Reference$0
            )
        )
    END
    ;

    sc_operation <-- deleteNode_AddressSpace(p_nodeId, p_b_deleteTargetReferences) =
    PRE
        p_nodeId : t_NodeId_i &
        p_nodeId : t_NodeId &
        p_b_deleteTargetReferences : BOOL
    THEN
        sc_operation,
        s_Node,
        a_NodeId,
        a_NodeClass,
        a_BrowseName,
        a_DisplayName,
        a_RolePermissions,
        a_Value,
        a_Value_StatusCode,
        a_Value_SourceTimestamp,
        a_IsAbstract,
        a_EventNotifier,
        a_DataType,
        a_ValueRank,
        a_ArrayDimensions,
        a_AccessLevel,
        a_AccessLevelEx,
        a_UserAccessLevel,
        a_Historizing,
        a_Executable,
        a_UserExecutable,
        a_ContainsNoLoops,
        a_Symmetric,
        a_DataTypeDefinition,
        Ref_HasTypeDefinition,
        Reference_SourceNode,
        Reference_ReferenceType,
        Reference_TargetNode,
        Reference_IsForward,
        Node_RefIndexEnd,
        RefIndex_Reference,
        ParentNode
        :(
            sc_operation : t_StatusCode_i &
            sc_operation : t_StatusCode &
            sc_operation : {e_sc_ok,
                            e_sc_bad_node_id_unknown,
                            e_sc_bad_out_of_memory,
                            e_sc_bad_internal_error,
                            e_sc_uncertain_reference_not_deleted} &
            s_Node                 <: t_Node &
            a_NodeId                : s_Node >-> t_NodeId        &
            a_NodeClass             : s_Node --> t_NodeClass     &
            a_BrowseName            : s_Node --> t_QualifiedName &
            a_DisplayName           : s_Node --> t_LocalizedText &
            a_RolePermissions       : s_Node +-> t_RolePermissionTypes &
            a_Value                 : s_Node +-> t_Variant   &
            a_Value_StatusCode      : s_Node +-> t_RawStatusCode &
            a_Value_SourceTimestamp : s_Node +-> t_Timestamp &
            a_IsAbstract            : s_Node +-> BOOL &
            a_EventNotifier         : s_Node +-> t_Byte &
            a_DataType              : s_Node +-> t_NodeId &
            a_ValueRank             : s_Node +-> t_ValueRank &
            a_ArrayDimensions       : s_Node +-> t_ArrayDimensions &
            a_AccessLevel           : s_Node +-> t_access_level &
            a_AccessLevelEx         : s_Node +-> t_access_level_ex &
            a_UserAccessLevel       : s_Node +-> t_access_level &
            a_Historizing           : s_Node +-> BOOL &
            a_Executable            : s_Node +-> BOOL &
            a_UserExecutable        : s_Node +-> BOOL &
            a_ContainsNoLoops       : s_Node +-> BOOL &
            a_Symmetric             : s_Node +-> BOOL &
            a_DataTypeDefinition    : s_Node +-> t_DataTypeDefinition_i &
            Ref_HasTypeDefinition   : s_Node +-> t_ExpandedNodeId &
            Reference_SourceNode    : t_Reference +-> t_NodeId         &
            Reference_ReferenceType : t_Reference +-> t_NodeId         &
            Reference_TargetNode    : t_Reference +-> t_ExpandedNodeId &
            Reference_IsForward     : t_Reference +-> BOOL             &
            Node_RefIndexEnd        : s_Node     +-> t_RefIndex  &
            RefIndex_Reference      : s_Node * t_RefIndex >+> t_Reference &
            ParentNode              : s_Node +-> s_Node &

            (sc_operation = e_sc_ok or sc_operation = e_sc_uncertain_reference_not_deleted =>
                // NodeId was existing in the add space: a_NodeId$0~(p_nodeId) exists and is unique.
                p_nodeId : ran(a_NodeId$0) &
                // We deleted it (and maybe other nodes).
                s_Node <: s_Node$0 - {a_NodeId$0~(p_nodeId)} &
                // Attributes
                a_NodeId                <: {a_NodeId$0~(p_nodeId)} <<| a_NodeId$0 &
                a_NodeClass             <: {a_NodeId$0~(p_nodeId)} <<| a_NodeClass$0 &
                a_BrowseName            <: {a_NodeId$0~(p_nodeId)} <<| a_BrowseName$0 &
                a_DisplayName           <: {a_NodeId$0~(p_nodeId)} <<| a_DisplayName$0 &
                a_RolePermissions       <: {a_NodeId$0~(p_nodeId)} <<| a_RolePermissions$0 &
                a_Value                 <: {a_NodeId$0~(p_nodeId)} <<| a_Value$0 &
                a_Value_StatusCode      <: {a_NodeId$0~(p_nodeId)} <<| a_Value_StatusCode$0 &
                a_Value_SourceTimestamp <: {a_NodeId$0~(p_nodeId)} <<| a_Value_SourceTimestamp$0 &
                a_IsAbstract            <: {a_NodeId$0~(p_nodeId)} <<| a_IsAbstract$0 &
                a_EventNotifier         <: {a_NodeId$0~(p_nodeId)} <<| a_EventNotifier$0 &
                a_DataType              <: {a_NodeId$0~(p_nodeId)} <<| a_DataType$0 &
                a_ValueRank             <: {a_NodeId$0~(p_nodeId)} <<| a_ValueRank$0 &
                a_ArrayDimensions       <: {a_NodeId$0~(p_nodeId)} <<| a_ArrayDimensions$0 &
                a_AccessLevel           <: {a_NodeId$0~(p_nodeId)} <<| a_AccessLevel$0 &
                a_AccessLevelEx         <: {a_NodeId$0~(p_nodeId)} <<| a_AccessLevelEx$0 &
                a_UserAccessLevel       <: {a_NodeId$0~(p_nodeId)} <<| a_UserAccessLevel$0 &
                a_Historizing           <: {a_NodeId$0~(p_nodeId)} <<| a_Historizing$0 &
                a_Executable            <: {a_NodeId$0~(p_nodeId)} <<| a_Executable$0 &
                a_UserExecutable        <: {a_NodeId$0~(p_nodeId)} <<| a_UserExecutable$0 &
                a_ContainsNoLoops       <: {a_NodeId$0~(p_nodeId)} <<| a_ContainsNoLoops$0 &
                a_Symmetric             <: {a_NodeId$0~(p_nodeId)} <<| a_Symmetric$0 &
                a_DataTypeDefinition    <: {a_NodeId$0~(p_nodeId)} <<| a_DataTypeDefinition$0 &
                Ref_HasTypeDefinition   <: {a_NodeId$0~(p_nodeId)} <<| Ref_HasTypeDefinition$0 &

                // References
                // p_nodeId has no references, and therefore no childs. References in the address space remain unchanged.
                (p_nodeId /: ran(Reference_SourceNode$0) =>
                    // Reference_SourceNode
                    Reference_SourceNode = Reference_SourceNode$0 &
                    // Reference_ReferenceType
                    Reference_ReferenceType = Reference_ReferenceType$0 &
                    // Reference_TargetNode
                    Reference_TargetNode = Reference_TargetNode$0 &
                    // Reference_IsForward
                    Reference_IsForward = Reference_IsForward$0 &
                    // RefIndex_Reference
                    RefIndex_Reference = RefIndex_Reference$0
                ) &
                // Delete references with SourceNode = p_nodeId. Those are Reference_SourceNode$0~[{p_nodeId}].
                (p_nodeId : ran(Reference_SourceNode$0) =>
                    // Reference_SourceNode
                    Reference_SourceNode <: Reference_SourceNode$0~[{p_nodeId}] <<| Reference_SourceNode$0 &
                    // Reference_ReferenceType
                    Reference_ReferenceType <: Reference_SourceNode$0~[{p_nodeId}] <<| Reference_ReferenceType$0 &
                    // Reference_TargetNode
                    Reference_TargetNode <: Reference_SourceNode$0~[{p_nodeId}] <<| Reference_TargetNode$0 &
                    // Reference_IsForward
                    Reference_IsForward <: Reference_SourceNode$0~[{p_nodeId}] <<| Reference_IsForward$0 &
                    // RefIndex_Reference
                    RefIndex_Reference <: RefIndex_Reference$0 |>> Reference_SourceNode$0~[{p_nodeId}]
                ) &
                // Delete reciprocal references (of deleted nodes references) with TargetNode = p_nodeId if the param is set.
                // It might also delete references in child nodes recursively.
                // Those references would be:
                // Reference_SourceNode~[conv_ExpandedNodeId_NodeId[Reference_TargetNode[RefIndex_Reference[{a_NodeId$0~(p_nodeId)}
                // * (1..Node_RefIndexEnd(a_NodeId$0~(p_nodeId)))]]]] <| Reference_TargetNode$0 |> {conv_ExpandedNodeId_NodeId~(p_nodeId)})
                // but we keep a simple inclusion as it is way too complicated and will not be proved as it is implemented in C code.
                (p_b_deleteTargetReferences = TRUE &
                 p_nodeId : ran(conv_ExpandedNodeId_NodeId) &
                 conv_ExpandedNodeId_NodeId~(p_nodeId) : ran(Reference_TargetNode)
                 =>
                    // Reference_TargetNode
                    Reference_TargetNode <: Reference_TargetNode$0 &
                    // Reference_ReferenceType
                    Reference_ReferenceType <: Reference_ReferenceType$0 &
                    // Reference_SourceNode
                    Reference_SourceNode <: Reference_SourceNode$0 &
                    // Reference_IsForward
                    Reference_IsForward <: Reference_IsForward$0 &
                    // RefIndex_Reference
                    RefIndex_Reference <: RefIndex_Reference$0
                  ) &

                  Node_RefIndexEnd <: {a_NodeId$0~(p_nodeId)} <<| Node_RefIndexEnd$0 &
                  // Delete also the associations of p_nodeId as a parent.
                  ParentNode <: {a_NodeId$0~(p_nodeId)} <<| ParentNode$0 |>> {a_NodeId$0~(p_nodeId)}
             ) &

             (sc_operation = e_sc_uncertain_reference_not_deleted =>
                 p_b_deleteTargetReferences = TRUE
             ) &

             (not(sc_operation = e_sc_ok or sc_operation = e_sc_uncertain_reference_not_deleted) =>
                s_Node                  = s_Node$0 &
                a_NodeId                = a_NodeId$0 &
                a_NodeClass             = a_NodeClass$0 &
                a_BrowseName            = a_BrowseName$0 &
                a_DisplayName           = a_DisplayName$0 &
                a_RolePermissions       = a_RolePermissions$0 &
                a_Value                 = a_Value$0 &
                a_Value_StatusCode      = a_Value_StatusCode$0 &
                a_Value_SourceTimestamp = a_Value_SourceTimestamp$0 &
                a_IsAbstract            = a_IsAbstract$0 &
                a_EventNotifier         = a_EventNotifier$0 &
                a_DataType              = a_DataType$0 &
                a_ValueRank             = a_ValueRank$0 &
                a_ArrayDimensions       = a_ArrayDimensions$0 &
                a_AccessLevel           = a_AccessLevel$0 &
                a_AccessLevelEx         = a_AccessLevelEx$0 &
                a_UserAccessLevel       = a_UserAccessLevel$0 &
                a_Historizing           = a_Historizing$0 &
                a_Executable            = a_Executable$0 &
                a_UserExecutable        = a_UserExecutable$0 &
                a_ContainsNoLoops       = a_ContainsNoLoops$0 &
                a_Symmetric             = a_Symmetric$0 &
                a_DataTypeDefinition    = a_DataTypeDefinition$0 &
                Ref_HasTypeDefinition   = Ref_HasTypeDefinition$0 &
                Reference_SourceNode    = Reference_SourceNode$0 &
                Reference_ReferenceType = Reference_ReferenceType$0 &
                Reference_TargetNode    = Reference_TargetNode$0 &
                Reference_IsForward     = Reference_IsForward$0 &
                Node_RefIndexEnd        = Node_RefIndexEnd$0 &
                RefIndex_Reference      = RefIndex_Reference$0 &
                ParentNode              = ParentNode$0
            )
        )
    END

END
