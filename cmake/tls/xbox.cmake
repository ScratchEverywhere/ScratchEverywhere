# XODK supplies its own TLS implementation; no second mbedTLS archive.
target_compile_definitions(se-interface INTERFACE SE_TLS_XBOX)

file(READ "${XODK_ROOT}/share/certificates/mozilla_ca_bundle.pem" XBOX_CA_BUNDLE)
configure_file("${CMAKE_CURRENT_LIST_DIR}/xbox_ca_bundle.hpp.in"
    "${CMAKE_CURRENT_BINARY_DIR}/xbox_ca_bundle.hpp" @ONLY)
