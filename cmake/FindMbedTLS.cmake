if(TARGET MbedTLS::MbedTLS)
  set(MbedTLS_FOUND TRUE)
  set(MBEDTLS_FOUND TRUE)
  set(MbedTLS_VERSION "3.6.3")

  set(MBEDTLS_INCLUDE_DIRS "${VCAM_MBEDTLS_INCLUDE_DIR}")
  set(MBEDTLS_INCLUDE_DIR "${VCAM_MBEDTLS_INCLUDE_DIR}")
  set(MbedTLS_INCLUDE_DIR "${VCAM_MBEDTLS_INCLUDE_DIR}")

  set(MBEDTLS_LIBRARIES mbedtls mbedx509 mbedcrypto bcrypt)
  set(MbedTLS_LIBRARIES mbedtls mbedx509 mbedcrypto bcrypt)
  set(MbedTLS_LIBRARY mbedtls)
  set(MbedCrypto_LIBRARY mbedcrypto)
  set(MbedX509_LIBRARY mbedx509)

  if(NOT TARGET MbedTLS::MbedCrypto)
    add_library(MbedTLS::MbedCrypto INTERFACE IMPORTED GLOBAL)
    set_target_properties(MbedTLS::MbedCrypto PROPERTIES
      INTERFACE_LINK_LIBRARIES "mbedcrypto;bcrypt"
      INTERFACE_INCLUDE_DIRECTORIES "${VCAM_MBEDTLS_INCLUDE_DIR}"
    )
  endif()

  if(NOT TARGET MbedTLS::MbedX509)
    add_library(MbedTLS::MbedX509 INTERFACE IMPORTED GLOBAL)
    set_target_properties(MbedTLS::MbedX509 PROPERTIES
      INTERFACE_LINK_LIBRARIES "mbedx509;mbedcrypto;bcrypt"
      INTERFACE_INCLUDE_DIRECTORIES "${VCAM_MBEDTLS_INCLUDE_DIR}"
    )
  endif()

  return()
endif()

message(FATAL_ERROR "FindMbedTLS.cmake expected FetchContent target MbedTLS::MbedTLS to exist.")
