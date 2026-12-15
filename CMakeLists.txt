# ========================================================================
# AgentRT Unified Protocols Module
#
# Copyright (C) 2026 SPHARX. All Rights Reserved.
# SPDX-FileCopyrightText: 2026 SPHARX.
# SPDX-License-Identifier: AGPL-3.0-or-later OR Apache-2.0
#
# 本模块提供统一的协议栈机制层，包括：
# 1. 统一协议接口与消息类型 (Common Layer)
# 2. 核心组件：路由器/转换器/扩展框架/注册中心 (Core Layer)
# 3. 标准协议适配器：MCP/A2A (Standards Layer)
# 4. 装配数据面：协议描述与转换端口 (Catalog Layer)
# 5. 统一接口定义 (Interfaces Layer)
#
# 厂商集成（OpenAI/OpenJiuwen/Claude/OpenClaw/ChinaEco）与框架适配
# （LangChain/AutoGen）不属机制核，按机制与策略分离原则迁出本仓。
# ========================================================================


# 编译选项
option(PROTOCOLS_ENABLE_A2A "Enable A2A protocol adapter" ON)

airy_print_info("[PROTOCOLS] Configuring protocols module (cJSON: ${AIRY_HAS_CJSON})")
airy_print_info("[PROTOCOLS]   MCP: ${PROTOCOLS_ENABLE_MCP}, A2A: ${PROTOCOLS_ENABLE_A2A}")

option(PROTOCOLS_ENABLE_MCP "Enable MCP protocol adapter" ON)
# P2-24: MCP cJSON core is cross-platform; only Unix socket transport is POSIX-only
if(WIN32)
    set(PROTOCOLS_ENABLE_MCP_TRANSPORT OFF CACHE BOOL "MCP Unix socket transport requires POSIX" FORCE)
else()
    set(PROTOCOLS_ENABLE_MCP_TRANSPORT ON CACHE BOOL "MCP Unix socket transport" FORCE)
endif()

# ============================================================
# 包含目录 (Include Directories)
# ============================================================
set(PROTOCOLS_INCLUDE_DIRS
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}/common/include
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/catalog/include
    ${CMAKE_CURRENT_SOURCE_DIR}/core/router/include
    ${CMAKE_CURRENT_SOURCE_DIR}/core/transformers/include
    ${CMAKE_CURRENT_SOURCE_DIR}/core/registry/include
    ${CMAKE_CURRENT_SOURCE_DIR}/standards/a2a/include
    ${CMAKE_CURRENT_SOURCE_DIR}/standards/mcp/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/platform/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/include
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/types
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/compat
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/logging
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/error
    ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/string
    # R-09-124: migrated from root global include_directories
    ${CMAKE_CURRENT_SOURCE_DIR}/../atoms/corekern/include
)

# R-09-124: all includes moved to target_include_directories below

# ============================================================
# 源文件 (Source Files) — Common Layer
# ============================================================
set(PROTOCOLS_COMMON_SOURCES
    common/src/unified_protocol.c
    # 消息对象侧面（释放/JSON 编码/名字解析）与协议栈生命周期分离
    common/src/unified_message.c
    common/src/unified_decode.c
    common/src/protocols_impl.c
    common/src/proto_http.c
    src/airy_protocol_interface.c
    src/protocol_toplevel_impl.c
)

# ============================================================
# 源文件 (Source Files) — Core Layer
# ============================================================
set(PROTOCOLS_CORE_SOURCES
    core/router/src/protocol_detect.c
    core/transformers/src/protocol_transformers.c
    core/registry/src/protocol_registry.c
    core/registry/src/protocol_registry_query.c
)

# ============================================================
# 源文件 (Source Files) — Standards Layer
# ============================================================
set(PROTOCOLS_STANDARDS_SOURCES
    standards/a2a/src/a2a_v03_adapter.c
    standards/a2a/src/a2a_v03_adapter_agent.c
    standards/a2a/src/a2a_v03_crypto.c
    standards/a2a/src/a2a_v03_adapter_auth.c
    standards/a2a/src/a2a_v03_adapter_cb.c
    standards/a2a/src/a2a_v03_adapter_msg.c
    standards/a2a/src/a2a_v03_adapter_route.c
    # 结果形态投影（G24 拆分：路由随方法集变化，本域随字段集变化）
    standards/a2a/src/a2a_v03_wire.c
    standards/a2a/src/a2a_v03_adapter_task.c
    # 标准层适配器提供商表：把协议类型绑定到随核发布的标准适配器，经
    # proto_std_providers() 供装配层查询（机制与策略分离接缝）。
    standards/src/protocol_std_providers.c
)
if(PROTOCOLS_ENABLE_MCP)
    list(APPEND PROTOCOLS_STANDARDS_SOURCES
        standards/mcp/src/mcp_v1_adapter.c
        standards/mcp/src/mcp_v1_adapter_registry.c
        standards/mcp/src/mcp_v1_adapter_cb.c
        standards/mcp/src/mcp_v1_adapter_prompt.c
        standards/mcp/src/mcp_v1_adapter_resource.c
        standards/mcp/src/mcp_v1_adapter_route.c
        standards/mcp/src/mcp_v1_adapter_sampling.c
        standards/mcp/src/mcp_v1_adapter_stream.c
        standards/mcp/src/mcp_v1_adapter_tool.c)
    # MCP client 子系统（mcp_client_*）为 POSIX-only：mcp_client_internal.h
    # 用 pid_t（C2061）且源码含 <strings.h>（C1083），Windows MSVC 实证编译
    # 失败。服务端 v1_adapter（cJSON 核心）跨平台保留；client 列 Windows 移植
    # 到 0.1.12/13 支持矩阵里程碑。Unix socket transport 已由
    # PROTOCOLS_ENABLE_MCP_TRANSPORT（WIN32 恒 OFF）单独门控。
    if(NOT WIN32)
        list(APPEND PROTOCOLS_STANDARDS_SOURCES
            standards/mcp/src/mcp_client.c
            standards/mcp/src/mcp_client_frame.c
            standards/mcp/src/mcp_client_http.c
            standards/mcp/src/mcp_client_rpc.c
            standards/mcp/src/mcp_client_stdio.c
            standards/mcp/src/mcp_client_tool.c)
    endif()
    if(PROTOCOLS_ENABLE_MCP_TRANSPORT)
        list(APPEND PROTOCOLS_STANDARDS_SOURCES
            standards/mcp/src/mcp_transport.c
            standards/mcp/src/mcp_transport_posix.c)
    endif()
endif()

# ============================================================
# 源文件 (Source Files) — Catalog Layer (装配数据)
# ============================================================
set(PROTOCOLS_CATALOG_SOURCES
    catalog/src/protocol_catalog_default.c
    catalog/src/protocol_catalog_transforms.c
    # O-8: 运行期厂商策略加载/查询（消费迁出的 Python 厂商清单）
    catalog/src/protocol_vendor_policy.c
)

# ============================================================
# 合并所有源文件
# ============================================================
set(PROTOCOLS_ALL_SOURCES
    ${PROTOCOLS_COMMON_SOURCES}
    ${PROTOCOLS_CORE_SOURCES}
    ${PROTOCOLS_CATALOG_SOURCES}
    ${PROTOCOLS_STANDARDS_SOURCES}
)

# ============================================================
# 头文件 (Header Files) — Common Layer
# ============================================================
set(PROTOCOLS_COMMON_HEADERS
    common/include/protocols.h
    include/unified_protocol.h
)

# ============================================================
# 头文件 (Header Files) — Core Layer
# ============================================================
set(PROTOCOLS_CATALOG_HEADERS
    catalog/include/protocol_vendor_policy.h
)

set(PROTOCOLS_CORE_HEADERS
    core/router/include/protocol_detect.h
    core/transformers/include/protocol_transformers.h
    core/registry/include/protocol_registry.h
)

# ============================================================
# 头文件 (Header Files) — Standards Layer
# ============================================================
set(PROTOCOLS_STANDARDS_HEADERS
    standards/a2a/include/a2a_v03_adapter.h
    standards/mcp/include/mcp_v1_adapter.h
    standards/mcp/include/mcp_client.h
    standards/mcp/include/mcp_transport.h
)

# ============================================================
# 合并所有头文件
# ============================================================
set(PROTOCOLS_ALL_HEADERS
    ${PROTOCOLS_COMMON_HEADERS}
    ${PROTOCOLS_CATALOG_HEADERS}
    ${PROTOCOLS_CORE_HEADERS}
    ${PROTOCOLS_STANDARDS_HEADERS}
)

# ============================================================
# 创建库目标
# ============================================================
add_library(airy_protocols ${PROTOCOLS_ALL_SOURCES})
target_include_directories(airy_protocols PUBLIC ${PROTOCOLS_INCLUDE_DIRS})

set_target_properties(airy_protocols PROPERTIES
    VERSION ${PROJECT_VERSION}
    SOVERSION 0
    OUTPUT_NAME airy_protocols
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
    POSITION_INDEPENDENT_CODE ON
)

if(TARGET airy_common)
    target_link_libraries(airy_protocols PRIVATE airy_common)
endif()
if(TARGET svc_common)
    target_link_libraries(airy_protocols PRIVATE svc_common)
endif()
target_link_libraries(airy_protocols PUBLIC airy_compile_defs)

if(AIRY_HAS_CURL)
    if(CURL_FOUND)
        target_link_libraries(airy_protocols PRIVATE ${CURL_LIBRARIES})
        target_include_directories(airy_protocols PRIVATE ${CURL_INCLUDE_DIRS})
    elseif(LIBCURL_FOUND)
        target_link_libraries(airy_protocols PRIVATE ${LIBCURL_LIBRARIES})
        target_include_directories(airy_protocols PRIVATE ${LIBCURL_INCLUDE_DIRS})
    endif()
endif()
if(AIRY_HAS_CJSON)
    if(cJSON_FOUND)
        target_link_libraries(airy_protocols PRIVATE cjson)
    elseif(CJSON_FOUND)
        target_link_libraries(airy_protocols PRIVATE ${CJSON_LIBRARIES})
        target_include_directories(airy_protocols PRIVATE ${CJSON_INCLUDE_DIRS})
    endif()
endif()

target_compile_definitions(airy_protocols PRIVATE
    PROTOCOLS_VERSION="${PROJECT_VERSION}"
    PROTO_REGISTRY_MAX_ADAPTERS=32
)
# The assembly layer binds the MCP adapter only when its sources are compiled.
if(PROTOCOLS_ENABLE_MCP)
    target_compile_definitions(airy_protocols PRIVATE AIRY_HAS_MCP=1)
endif()
if(MSVC)
    target_compile_options(airy_protocols PRIVATE /wd4100 /wd4189)
endif()

# 安装目标 — 库
install(TARGETS airy_protocols
    ARCHIVE DESTINATION lib
    LIBRARY DESTINATION lib
    RUNTIME DESTINATION bin
)

# 安装目标 — 头文件
install(FILES ${PROTOCOLS_ALL_HEADERS}
    DESTINATION include/agentrt/protocols
)

# ============================================================
# 构建信息输出
# ============================================================
airy_print_info("")
airy_print_info("=== AgentRT Protocols Module v${PROJECT_VERSION} ===")
airy_print_info("  Common sources:   ${PROTOCOLS_COMMON_SOURCES}")
airy_print_info("  Core sources:     ${PROTOCOLS_CORE_SOURCES}")
airy_print_info("  Standard sources: ${PROTOCOLS_STANDARDS_SOURCES}")
airy_print_info("  Total source files: ${PROTOCOLS_ALL_SOURCES}")
airy_print_info("  Total header files: ${PROTOCOLS_ALL_HEADERS}")
airy_print_info("==============================================")
airy_print_info("")

# ============================================================
# Unit Tests
# ============================================================
# Windows 支持矩阵（0.1.10 起）：协议适配器单测依赖 daemons svc_common
# 服务框架与 POSIX socket（mcp_transport），MSVC 下 LNK1181 实证缺
# svc_common.lib 且 transport 编译不可达；Windows 门禁先保库编译绿，
# 协议单测随 MCP client/transport 移植到 0.1.12/13 再开。
if(BUILD_TESTS AND NOT WIN32)
    set(PROTOCOL_TEST_INCLUDE_DIRS
        ${CMAKE_CURRENT_SOURCE_DIR}/common/include
        ${CMAKE_CURRENT_SOURCE_DIR}/core/transformers/include
        ${CMAKE_CURRENT_SOURCE_DIR}/core/router/include
        ${CMAKE_CURRENT_SOURCE_DIR}/core/registry/include
        ${CMAKE_CURRENT_SOURCE_DIR}/standards/a2a/include
        ${CMAKE_CURRENT_SOURCE_DIR}/standards/mcp/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/platform/include
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/types
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/error
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/memory
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/sync
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/compat
        ${CMAKE_CURRENT_SOURCE_DIR}/../commons/utils/observability
        ${CMAKE_CURRENT_SOURCE_DIR}/../atoms/corekern/include
    )

    # Mechanism-level adapters: A2A / MCP are part of the standards layer.
    if(PROTOCOLS_ENABLE_A2A)
        add_executable(test_a2a_adapter tests/test_a2a_adapter.c)
        target_compile_definitions(test_a2a_adapter PRIVATE AIRY_COMPLIANCE_IMPL)
        target_include_directories(test_a2a_adapter PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
        target_link_libraries(test_a2a_adapter PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
        if(UNIX)
            target_link_libraries(test_a2a_adapter PRIVATE pthread)
        endif()
        add_test(NAME test_a2a_adapter COMMAND test_a2a_adapter)
    endif()

    if(PROTOCOLS_ENABLE_MCP)
        add_executable(test_mcp_adapter tests/test_mcp_adapter.c)
        target_compile_definitions(test_mcp_adapter PRIVATE AIRY_COMPLIANCE_IMPL)
        target_include_directories(test_mcp_adapter PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
        target_link_libraries(test_mcp_adapter PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
        if(UNIX)
            target_link_libraries(test_mcp_adapter PRIVATE pthread)
        endif()
        add_test(NAME test_mcp_adapter COMMAND test_mcp_adapter)

        # 已通告能力必须可路由：sampling/completion 的 JSON 解码与回包。
        add_executable(test_mcp_route tests/test_mcp_route.c)
        target_compile_definitions(test_mcp_route PRIVATE AIRY_COMPLIANCE_IMPL)
        target_include_directories(test_mcp_route PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
        target_link_libraries(test_mcp_route PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
        if(UNIX)
            target_link_libraries(test_mcp_route PRIVATE pthread)
        endif()
        add_test(NAME test_mcp_route COMMAND test_mcp_route)

        add_executable(test_mcp_json tests/test_mcp_json.c)
        target_compile_definitions(test_mcp_json PRIVATE AIRY_COMPLIANCE_IMPL)
        target_include_directories(test_mcp_json PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
        target_link_libraries(test_mcp_json PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
        if(UNIX)
            target_link_libraries(test_mcp_json PRIVATE pthread)
        endif()
        add_test(NAME test_mcp_json COMMAND test_mcp_json)

        # P0-4：SSE 帧字节级回归，ctest 名称与 §45.23 施工卡一致。
        add_executable(test_mcp_stream tests/test_mcp_stream.c)
        target_compile_definitions(test_mcp_stream PRIVATE AIRY_COMPLIANCE_IMPL)
        target_include_directories(test_mcp_stream PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
        target_link_libraries(test_mcp_stream PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
        if(UNIX)
            target_link_libraries(test_mcp_stream PRIVATE pthread)
        endif()
        add_test(NAME mcp_stream_test_event_framing COMMAND test_mcp_stream)
    endif()

    # Mechanism-level tests: pure core, no adapter feature required.
    add_executable(test_protocol_registry tests/test_protocol_registry.c)
    target_compile_definitions(test_protocol_registry PRIVATE AIRY_COMPLIANCE_IMPL)
    target_include_directories(test_protocol_registry PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
    target_link_libraries(test_protocol_registry PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
    if(UNIX)
        target_link_libraries(test_protocol_registry PRIVATE pthread)
    endif()
    add_test(NAME test_protocol_registry COMMAND test_protocol_registry)

    add_executable(test_protocol_detect tests/test_protocol_detect.c)
    target_compile_definitions(test_protocol_detect PRIVATE AIRY_COMPLIANCE_IMPL)
    target_include_directories(test_protocol_detect PRIVATE ${PROTOCOL_TEST_INCLUDE_DIRS})
    target_link_libraries(test_protocol_detect PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
    if(UNIX)
        target_link_libraries(test_protocol_detect PRIVATE pthread)
    endif()
    add_test(NAME test_protocol_detect COMMAND test_protocol_detect)

    # 厂商清单注册面（g48 R6：加载/字段固化/重复 id 去重/多路查询/能力位）。
    # protocol_vendor_policy.h 位于 catalog/include（内部头不外扬），
    # 公共 include 列表未含，此处单独补路径。
    add_executable(test_vendor_policy tests/test_vendor_policy.c)
    target_compile_definitions(test_vendor_policy PRIVATE AIRY_COMPLIANCE_IMPL)
    target_include_directories(test_vendor_policy PRIVATE
        ${PROTOCOL_TEST_INCLUDE_DIRS}
        ${CMAKE_CURRENT_SOURCE_DIR}/catalog/include)
    target_link_libraries(test_vendor_policy PRIVATE airy_protocols airy_common svc_common airy_platform_libs)
    if(UNIX)
        target_link_libraries(test_vendor_policy PRIVATE pthread)
    endif()
    add_test(NAME test_vendor_policy COMMAND test_vendor_policy)
endif()
