# Checks built binaries for the store address (ctest lufsmaxx_store_url_test, plugin/CMakeLists.txt).
#
#   cmake -DFILES=<a;b;...> -DEXPECTED=<n> -DOWN=<a;...> -DOWN_EXPECTED=<m> -DSTORE=<url> -P CheckStoreUrl.cmake
#
# FILES: every binary to check; none may hold the old store address (the host name that ends in
# "workers" "." "dev", in any case). OWN: the binaries that use the store (activation or the update check);
# each must hold STORE, the configured address. EXPECTED and OWN_EXPECTED are the list lengths
# the caller meant to pass, so a list split on its way here fails instead of checking less.

list(LENGTH FILES file_count)
list(LENGTH OWN own_count)

if(NOT file_count EQUAL EXPECTED)
    message(FATAL_ERROR "expected ${EXPECTED} files, got ${file_count}: the list was split")
endif()

if(NOT own_count EQUAL OWN_EXPECTED)
    message(FATAL_ERROR "expected ${OWN_EXPECTED} files that hold the store address, got ${own_count}: the list was split")
endif()

if(own_count GREATER 0 AND STORE STREQUAL "")
    message(FATAL_ERROR "STORE is empty")
endif()

foreach(f IN LISTS FILES OWN)
    if(NOT EXISTS "${f}")
        message(FATAL_ERROR "${f}: missing")
    endif()
endforeach()

foreach(f IN LISTS FILES)
    file(STRINGS "${f}" hits REGEX "[Ww][Oo][Rr][Kk][Ee][Rr][Ss][.][Dd][Ee][Vv]")
    if(hits)
        message(FATAL_ERROR "${f}: holds the old store address")
    endif()
endforeach()

# Not anchored: a string read from a binary can have other printable bytes next to it.
string(REPLACE "." "[.]" pattern "${STORE}")

foreach(f IN LISTS OWN)
    file(STRINGS "${f}" own REGEX "${pattern}")
    if(NOT own)
        message(FATAL_ERROR "${f}: does not hold the store address ${STORE}")
    endif()
endforeach()

message(STATUS "checked ${file_count} files, ${own_count} hold the store address")
