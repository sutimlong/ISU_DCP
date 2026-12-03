# asdcplib (CineCert, BSD-3-Clause): MXF writing/reading for the packaging layer.
#
# Not in Homebrew/apt in a usable form, so it is built from a pinned release
# tarball (SHA-256 checked) as an ExternalProject, statically, without
# Xerces (we never let asdcplib parse XML: the Timed Text descriptor is filled
# from our own model). Set DCP_ASDCPLIB_ROOT to use an existing install
# (include/AS_DCP.h, lib/libasdcp.a, lib/libkumu.a) instead.
#
# Provides: asdcp::asdcp (imported, static, links OpenSSL::Crypto) and
# DCP_ASDCP_INFO (path of the asdcp-info tool, for cross-check tests).

set(DCP_ASDCPLIB_ROOT "" CACHE PATH "Existing asdcplib install prefix (empty: build the pinned release)")

set(_asdcp_tag rel_2_13_2)
set(_asdcp_sha256 ee40998f737d5751cf9157c4c416f2ef4f63fc5bdae579afefbb91a3265e6039)

if(DCP_ASDCPLIB_ROOT)
  set(_asdcp_prefix ${DCP_ASDCPLIB_ROOT})
else()
  include(ExternalProject)
  set(_asdcp_prefix ${CMAKE_BINARY_DIR}/_deps/asdcplib-install)
  ExternalProject_Add(asdcplib_ext
    URL https://github.com/cinecert/asdcplib/archive/refs/tags/${_asdcp_tag}.tar.gz
    URL_HASH SHA256=${_asdcp_sha256}
    DOWNLOAD_EXTRACT_TIMESTAMP ON
    PREFIX ${CMAKE_BINARY_DIR}/_deps/asdcplib
    CMAKE_ARGS
      -DCMAKE_BUILD_TYPE=Release
      -DCMAKE_INSTALL_PREFIX=${_asdcp_prefix}
      -DCMAKE_POLICY_VERSION_MINIMUM=3.5
      -DCMAKE_POSITION_INDEPENDENT_CODE=ON
      -DBUILD_SHARED_LIBS=OFF
      -DWITHOUT_XML=ON
      -DOpenSSLLib_PATH=${OPENSSL_CRYPTO_LIBRARY}
      -DOpenSSLLib_include_DIR=${OPENSSL_INCLUDE_DIR}
      -DCMAKE_OSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET}
    BUILD_BYPRODUCTS
      ${_asdcp_prefix}/lib/libasdcp${CMAKE_STATIC_LIBRARY_SUFFIX}
      ${_asdcp_prefix}/lib/libkumu${CMAKE_STATIC_LIBRARY_SUFFIX}
  )
  file(MAKE_DIRECTORY ${_asdcp_prefix}/include)
endif()

# asdcplib names its targets "libasdcp"/"libkumu" with an empty prefix, so the
# archives are libasdcp.a / libkumu.a (libasdcp.lib on Windows).
add_library(asdcp_kumu STATIC IMPORTED GLOBAL)
set_target_properties(asdcp_kumu PROPERTIES
  IMPORTED_LOCATION ${_asdcp_prefix}/lib/libkumu${CMAKE_STATIC_LIBRARY_SUFFIX}
  INTERFACE_LINK_LIBRARIES OpenSSL::Crypto)
add_library(asdcp_lib STATIC IMPORTED GLOBAL)
set_target_properties(asdcp_lib PROPERTIES
  IMPORTED_LOCATION ${_asdcp_prefix}/lib/libasdcp${CMAKE_STATIC_LIBRARY_SUFFIX}
  INTERFACE_INCLUDE_DIRECTORIES ${_asdcp_prefix}/include
  INTERFACE_LINK_LIBRARIES asdcp_kumu)
add_library(asdcp::asdcp INTERFACE IMPORTED GLOBAL)
set_target_properties(asdcp::asdcp PROPERTIES INTERFACE_LINK_LIBRARIES asdcp_lib)
if(NOT DCP_ASDCPLIB_ROOT)
  add_dependencies(asdcp_lib asdcplib_ext)
  add_dependencies(asdcp_kumu asdcplib_ext)
endif()

set(DCP_ASDCP_INFO ${_asdcp_prefix}/bin/asdcp-info${CMAKE_EXECUTABLE_SUFFIX})
