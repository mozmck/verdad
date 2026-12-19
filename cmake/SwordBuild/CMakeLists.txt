# Build the vendored SWORD library as a private static dependency.
#
# SWORD's own CMakeLists installs its library, headers, pkg-config file and
# data. We only consume the library target, so swallow those install rules.
# This wrapper is added at the very end of the top-level CMakeLists so the
# no-op install() does not affect Verdad's own install rules.

function(install)
endfunction()

# Don't register SWORD's slow cppcheck target/test in our build.
set(CMAKE_DISABLE_FIND_PACKAGE_cppcheck TRUE)

add_subdirectory(
    "${VERDAD_SWORD_SOURCE_DIR}"
    "${VERDAD_SWORD_BINARY_DIR}"
    EXCLUDE_FROM_ALL
)
