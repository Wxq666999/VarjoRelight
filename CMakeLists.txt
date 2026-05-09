project(VarjoRelight)
cmake_minimum_required(VERSION 3.12)
set (CMAKE_CXX_STANDARD 17)
# "Detect" platform to set correct imported locations
if(DEFINED ENV{Platform})
  if("$ENV{Platform}" STREQUAL "x86")
    set(_arch "x86")
  elseif("$ENV{Platform}" STREQUAL "x64")
    set(_arch "x86_64")
  endif()
else()
  set(_arch "x86_64")
endif()

# If running on cmake > 3.19, set cmp0111 to old to avoid spamming
# warnings/error to console when generating a project.
if (POLICY CMP0111)
  cmake_policy(SET CMP0111 OLD)
endif()

################ 第三方库 ################
include(external/Dependencies.cmake)

################ 源文件配置 ################
# ---------------------------------------------------------
# 1. 源文件与资源收集 (添加 CONFIGURE_DEPENDS 实现新建文件自动感应)
# ---------------------------------------------------------
file(GLOB_RECURSE SRCS CONFIGURE_DEPENDS "src/*.cpp")
file(GLOB_RECURSE INCS CONFIGURE_DEPENDS "include/*.h" "include/*.hpp")
file(GLOB_RECURSE SHADERS CONFIGURE_DEPENDS "shaders/*.hlsl" "shaders/*.hlsli")

# ---------------------------------------------------------
# 2. 定义可执行目标 (把头文件 INCS 也加进去，让 VS 能够显示它们)
# ---------------------------------------------------------
foreach(config DEBUG RELEASE RELWITHDEBINFO MINSIZEREL)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${config} ${CMAKE_BINARY_DIR}/bin/)
    set(CMAKE_LIBRARY_OUTPUT_DIRECTORY_${config} ${CMAKE_BINARY_DIR}/bin/)
    set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY_${config} ${CMAKE_BINARY_DIR}/bin/)
endforeach()
add_executable(${PROJECT_NAME} ${SRCS} ${INCS} ${SHADERS})

# ---------------------------------------------------------
# 3. 目标属性配置 (头文件路径、宏定义、IDE 组织)
# ---------------------------------------------------------
target_include_directories(${PROJECT_NAME} PRIVATE 
    "include" 
    "shaders"
)

target_compile_definitions(${PROJECT_NAME} PRIVATE 
    UNICODE 
    _UNICODE 
    NOMINMAX
)

source_group(TREE ${CMAKE_CURRENT_SOURCE_DIR} FILES ${SRCS} ${INCS} ${SHADERS})

# ---------------------------------------------------------
# 4. 链接第三方库
# ---------------------------------------------------------
target_link_libraries(${PROJECT_NAME} PRIVATE 
    GLM::GLM
    d3d11
    dxgi
    d3dcompiler
    VarjoLib
    onnxruntime
)

# ---------------------------------------------------------
# 5. 平台与 IDE 专属定制 (Visual Studio QoL)
# ---------------------------------------------------------
if(MSVC)
    # Shader 预编译配置
    set_property(SOURCE ${SHADERS} PROPERTY VS_SHADER_TYPE Compute)
    set_property(SOURCE ${SHADERS} PROPERTY VS_SHADER_MODEL 5.0)
    set_property(SOURCE ${SHADERS} PROPERTY VS_SHADER_OBJECT_FILE_NAME "${CMAKE_BINARY_DIR}/bin/%(Filename).cso")
    
    # 调试体验优化
    set_target_properties(${PROJECT_NAME} PROPERTIES 
        VS_DEBUGGER_WORKING_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
        VS_DEBUGGER_COMMAND_ARGUMENTS "--console"
        LINK_FLAGS "/SUBSYSTEM:CONSOLE"
    )
endif()


################ .dll拷贝到可执行文件目录 ################


foreach(_shader_file ${SHADERS})
  add_custom_command(
    TARGET ${PROJECT_NAME}
    POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy ${_shader_file} ${CMAKE_BINARY_DIR}/bin/
  )
endforeach()

if(NOT "${CMAKE_SOURCE_DIR}" STREQUAL "${CMAKE_BINARY_DIR}")
    message("Copying DLL files from ${CMAKE_SOURCE_DIR} to ${CMAKE_BINARY_DIR}")
    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/bin
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/external/Varjo/lib/VarjoLib.dll ${CMAKE_BINARY_DIR}/bin/
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/external/OpenVR/bin/${_arch}/$<CONFIG>/openvr_api.dll ${CMAKE_BINARY_DIR}/bin/
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/external/onnxruntime.directml.1.22.1/lib/onnxruntime.dll ${CMAKE_BINARY_DIR}/bin/
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/external/onnxruntime.directml.1.22.1/lib/onnxruntime_providers_shared.dll ${CMAKE_BINARY_DIR}/bin/
        COMMAND ${CMAKE_COMMAND} -E copy ${CMAKE_SOURCE_DIR}/external/microsoft.ai.directml.1.15.4/bin/x64-win/DirectML.dll ${CMAKE_BINARY_DIR}/bin/
    )
endif()

