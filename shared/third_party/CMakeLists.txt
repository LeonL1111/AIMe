# Frozen native dependencies shared by the desktop targets.
set(BUILD_SHARED_LIBS OFF)
set(BUILD_TESTING OFF)
set(CMAKE_FIND_PACKAGE_PREFER_CONFIG ON)
set(CMAKE_DISABLE_FIND_PACKAGE_PkgConfig TRUE)
set(CMAKE_DISABLE_FIND_PACKAGE_ZLIBNG TRUE)
set(SKIP_INSTALL_ALL ON)
foreach(policy IN ITEMS CMP0082 CMP0128 CMP0156)
    if(POLICY ${policy})
        cmake_policy(SET ${policy} NEW)
        set(CMAKE_POLICY_DEFAULT_${policy} NEW)
    endif()
endforeach()
set(FETCHCONTENT_FULLY_DISCONNECTED ON CACHE BOOL "Use frozen local sources" FORCE)
set(FETCHCONTENT_UPDATES_DISCONNECTED ON CACHE BOOL "Do not update sources" FORCE)

foreach(option IN ITEMS
        ZLIB_BUILD_SHARED ZLIB_BUILD_TESTING ZLIB_INSTALL
        XZ_NLS XZ_TOOL_XZ XZ_TOOL_XZDEC XZ_TOOL_LZMADEC XZ_TOOL_LZMAINFO XZ_DOC
        ZSTD_BUILD_SHARED ZSTD_BUILD_PROGRAMS ZSTD_BUILD_TESTS ZSTD_BUILD_CONTRIB
        ZSTD_LEGACY_SUPPORT ZSTD_USE_STATIC_RUNTIME
        SPDLOG_BUILD_SHARED SPDLOG_BUILD_ALL SPDLOG_BUILD_EXAMPLE SPDLOG_BUILD_EXAMPLE_HO
        SPDLOG_BUILD_TESTS SPDLOG_BUILD_TESTS_HO SPDLOG_BUILD_BENCH SPDLOG_INSTALL
        SPDLOG_FMT_EXTERNAL SPDLOG_FMT_EXTERNAL_HO SPDLOG_USE_STD_FORMAT
        MZ_FETCH_LIBS MZ_FORCE_FETCH_LIBS MZ_COMPAT MZ_PKCRYPT MZ_WZAES MZ_OPENSSL
        MZ_LIBBSD MZ_LIBCOMP MZ_ICONV MZ_BUILD_TESTS MZ_BUILD_UNIT_TESTS MZ_BUILD_FUZZ_TESTS)
    set(${option} OFF CACHE BOOL "AIMe frozen dependency configuration" FORCE)
endforeach()
foreach(option IN ITEMS ZLIB_BUILD_STATIC ZSTD_BUILD_STATIC
        SPDLOG_WCHAR_SUPPORT SPDLOG_WCHAR_FILENAMES SPDLOG_PREVENT_CHILD_FD
        SPDLOG_DISABLE_DEFAULT_LOGGER MZ_ZLIB MZ_BZIP2 MZ_LZMA MZ_ZSTD MZ_DECOMPRESS_ONLY)
    set(${option} ON CACHE BOOL "AIMe frozen dependency configuration" FORCE)
endforeach()

add_subdirectory(zlib EXCLUDE_FROM_ALL)
add_library(aime_bzip2 STATIC
    bzip2/blocksort.c bzip2/bzlib.c bzip2/compress.c bzip2/crctable.c
    bzip2/decompress.c bzip2/huffman.c bzip2/randtable.c)
target_include_directories(aime_bzip2 PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/bzip2")
target_compile_definitions(aime_bzip2 PRIVATE BZ_NO_STDIO)
add_subdirectory(xz EXCLUDE_FROM_ALL)
add_subdirectory(zstd/build/cmake zstd EXCLUDE_FROM_ALL)
add_library(zstd::libzstd_static ALIAS libzstd_static)
add_subdirectory(spdlog EXCLUDE_FROM_ALL)

# minizip-ng uses find_package; point it at the targets above without host-library fallback.
set(AIME_DEP_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}")
set(AIME_DEP_BINARY "${CMAKE_CURRENT_BINARY_DIR}")
foreach(package IN ITEMS ZLIB BZip2 LibLZMA ZSTD)
    set(${package}_DIR "${CMAKE_CURRENT_BINARY_DIR}/packages/${package}")
    configure_file("cmake/${package}Config.cmake.in"
        "${${package}_DIR}/${package}Config.cmake" @ONLY)
endforeach()
add_subdirectory(minizip-ng EXCLUDE_FROM_ALL)
foreach(feature IN ITEMS MZ_ZLIB MZ_BZIP2 MZ_LZMA MZ_ZSTD)
    if(NOT ${feature})
        message(FATAL_ERROR "Frozen compression backend missing: ${feature}")
    endif()
endforeach()
if(MZ_FETCH_LIBS OR MZ_FORCE_FETCH_LIBS OR MZ_PKCRYPT OR MZ_WZAES OR MZ_OPENSSL)
    message(FATAL_ERROR "Dependency download/encryption violates the frozen configuration")
endif()
