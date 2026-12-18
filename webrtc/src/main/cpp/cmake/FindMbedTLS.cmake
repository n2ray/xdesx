# For libsrtp, inside libdatachannel: Mbed TLS is the one built here, not an installed one
set(MbedTLS_FOUND TRUE)
set(MBEDTLS_INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}/../mbedtls/include")
set(MBEDTLS_LIBRARIES MbedTLS::MbedTLS)
