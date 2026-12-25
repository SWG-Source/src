# Prefer the 8-bit PCRE2 API. Keep the original library for older appliances.
# Look up each pair separately so an incremental build cannot mix the two ABIs.
set(_pcre_roots $ENV{PCRE_ROOT} ${PCRE_ROOT})
find_path(PCRE2_INCLUDE_DIR pcre2.h HINTS ${_pcre_roots} ${PCRE_INCLUDEDIR} PATH_SUFFIXES include)
find_library(PCRE2_LIBRARY NAMES pcre2-8 HINTS ${_pcre_roots} ${PCRE_LIBRARYDIR} PATH_SUFFIXES lib)

if(PCRE2_INCLUDE_DIR AND PCRE2_LIBRARY)
    set(PCRE_INCLUDE_DIR "${PCRE2_INCLUDE_DIR}")
    set(PCRE_LIBRARY "${PCRE2_LIBRARY}")
    set(PCRE_USE_PCRE2 TRUE)
else()
    find_path(PCRE_INCLUDE_DIR pcre.h HINTS ${_pcre_roots} ${PCRE_INCLUDEDIR} PATH_SUFFIXES include)
    find_library(PCRE_LIBRARY NAMES pcre libpcre HINTS ${_pcre_roots} ${PCRE_LIBRARYDIR} PATH_SUFFIXES lib)
    set(PCRE_USE_PCRE2 FALSE)
endif()
unset(_pcre_roots)

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(PCRE DEFAULT_MSG PCRE_LIBRARY PCRE_INCLUDE_DIR)

mark_as_advanced(PCRE_ROOT PCRE_INCLUDE_DIR PCRE_LIBRARY PCRE2_INCLUDE_DIR PCRE2_LIBRARY)
