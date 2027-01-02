# One doctest binary per native/tests/<name>_test.cpp, linked against every module.
#
# A test file that defines MH4N_TEST_OWN_MAIN (a line `#define MH4N_TEST_OWN_MAIN`) supplies its
# own main (for subprocess tests); it still gets doctest's implementation. All others get a main
# that runs doctest.
add_library(mh4n_test_doctest STATIC support/doctest_impl.cpp)
target_link_libraries(mh4n_test_doctest PUBLIC doctest::doctest)
target_compile_options(mh4n_test_doctest PRIVATE $<IF:$<BOOL:${MSVC}>,/w,-w>)

add_library(mh4n_test_main STATIC support/test_main.cpp)
target_link_libraries(mh4n_test_main PUBLIC mh4n_test_doctest)
target_compile_options(mh4n_test_main PRIVATE $<IF:$<BOOL:${MSVC}>,/w,-w>)

# Under ThreadSanitizer (the native-tsan job) a test runs many times slower: present_test's draws on lavapipe take
# 20 s in the plain build and passed 300 s there, so that build gets 1800 s.
if (CMAKE_CXX_FLAGS MATCHES "-fsanitize=thread")
    set(mh4n_test_timeout 1800)
else()
    set(mh4n_test_timeout 300)
endif()

file(GLOB test_sources CONFIGURE_DEPENDS LIST_DIRECTORIES false "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp")
list(SORT test_sources)
foreach (source IN LISTS test_sources)
    get_filename_component(test_name "${source}" NAME_WE)
    file(READ "${source}" text)
    add_executable(${test_name} "${source}")
    target_link_libraries(${test_name} PRIVATE mh4n::all mh4n_warnings)
    if (text MATCHES "(^|\n)[ \t]*#[ \t]*define[ \t]+MH4N_TEST_OWN_MAIN")
        target_link_libraries(${test_name} PRIVATE mh4n_test_doctest)
    else()
        target_link_libraries(${test_name} PRIVATE mh4n_test_main)
    endif()
    if (test_name STREQUAL "gpu_tev_test")
        # Hundreds of synchronous Vulkan draws make the whole binary exceed a
        # single timeout on llvmpipe. Give every literal doctest case the same
        # timeout independently, keeping every case in the normal CTest run.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
        string(REGEX MATCHALL [[TEST_CASE\("([^"]+)"\)]] mh4n_tev_cases "${text}")
        if (NOT mh4n_tev_cases)
            message(FATAL_ERROR "No literal TEST_CASE names found in ${source}")
        endif()
        foreach (mh4n_tev_case IN LISTS mh4n_tev_cases)
            string(REGEX REPLACE [[^TEST_CASE\("([^"]+)"\)$]] "\\1" mh4n_tev_case_name "${mh4n_tev_case}")
            set(mh4n_tev_test_name "${test_name}/${mh4n_tev_case_name}")
            add_test(NAME "${mh4n_tev_test_name}" COMMAND ${test_name} "--test-case=${mh4n_tev_case_name}")
            set_tests_properties("${mh4n_tev_test_name}" PROPERTIES TIMEOUT ${mh4n_test_timeout})
            if (mh4n_tev_case_name STREQUAL "output/every_logic_op_is_the_hardware_op_or_the_shaders_and_both_are_the_software_renderers"
                AND mh4n_test_timeout LESS 900)
                # This case compiles every logic-op variant on a cold software driver.
                set_tests_properties("${mh4n_tev_test_name}" PROPERTIES TIMEOUT 900)
            endif()
        endforeach()
    else()
        add_test(NAME ${test_name} COMMAND ${test_name})
        set_tests_properties(${test_name} PROPERTIES TIMEOUT ${mh4n_test_timeout})
    endif()
endforeach()
