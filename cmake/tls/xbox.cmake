# XODK supplies its own TLS implementation; no second mbedTLS archive.
target_compile_definitions(se-interface INTERFACE SE_TLS_XBOX)
