set(MSVC_WARNINGS
    /W4
    /w14254
    /w14265
    /w14287
    /we4289
    /w14311
    /w14545
    /w14546
    /w14547
    /w14549
    /w14555
    /w14640
    /w14826
    /w14905
    /w14906
    /w14928
    /permissive-
    /wd4242
    /wd4263
    /wd4296
    /wd4619
)

set(GCC_CLANG_WARNINGS
    -Wall
    -Wextra
    -Wshadow
    -Wnon-virtual-dtor
    -Wcast-align
    -Wunused
    -Woverloaded-virtual
    -Wpedantic
    -Wsign-conversion
    -Wformat-security
    -Wformat-y2k
    -Wimplicit-fallthrough
    -Wstrict-aliasing
    -Wuninitialized
    -Wsign-compare
    -Wunreachable-code
    -Wno-ignored-qualifiers
    -Wswitch-enum
    -Wdeprecated
    -Wmissing-field-initializers
    -Wzero-as-null-pointer-constant
    -Wreorder
)

set(CLANG_WARNINGS
    ${GCC_CLANG_WARNINGS}
    -Wconversion
    -Wnull-dereference
    -Wshadow-all
    -Wshorten-64-to-32
    -Wconditional-uninitialized
    -Wconstant-conversion
    -Wbool-conversion
    -Wextra-semi
    -Wnullable-to-nonnull-conversion
    -Wshift-sign-overflow
    -Wint-conversion
    -Winconsistent-missing-destructor-override
)

set(GCC_WARNINGS
    ${GCC_CLANG_WARNINGS}
    -Wmisleading-indentation
    -Wduplicated-cond
    -Wno-maybe-uninitialized
)

if(CMAKE_COMPILE_WARNING_AS_ERROR)
  message(STATUS "Warnings are treated as errors")
endif()

if(MSVC)
  set(PROJECT_WARNINGS_CXX ${MSVC_WARNINGS})
elseif(CMAKE_CXX_COMPILER_ID MATCHES ".*Clang")
  set(PROJECT_WARNINGS_CXX ${CLANG_WARNINGS})
elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  set(PROJECT_WARNINGS_CXX ${GCC_WARNINGS})
else()
  message(AUTHOR_WARNING "No compiler warnings set for CXX compiler: '${CMAKE_CXX_COMPILER_ID}'")
endif()

set(PROJECT_WARNINGS_C "${PROJECT_WARNINGS_CXX}")
