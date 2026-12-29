if(MSVC)
    set(_coverage_flags /clang:-fprofile-instr-generate /clang:-fcoverage-mapping)
    get_filename_component(_profile_dir "${_csec_clang_builtins}" DIRECTORY)
    target_link_directories(tess_passes INTERFACE "${_profile_dir}")
else()
    set(_coverage_flags -fprofile-instr-generate -fcoverage-mapping)
    target_link_options(tess_passes INTERFACE -fprofile-instr-generate)
endif()

foreach(_group frontend backend)
    set(_manifest "${CMAKE_CURRENT_SOURCE_DIR}/tests/coverage/${_group}.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_manifest}")
    file(STRINGS "${_manifest}" _sources REGEX "[.]cpp$")
    foreach(_source IN LISTS _sources)
        set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/src/${_source}" APPEND PROPERTY
            COMPILE_OPTIONS "$<$<STREQUAL:$<TARGET_PROPERTY:NAME>,tess_passes>:${_coverage_flags}>")
    endforeach()
endforeach()

add_custom_target(tess-coverage-library
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/lib" "${CMAKE_CURRENT_BINARY_DIR}/coverage/lib"
    VERBATIM)
add_dependencies(tess tess-coverage-library)
add_dependencies(tess-frontend-tests tess-coverage-library)

foreach(_config Debug Release)
    string(TOUPPER "${_config}" _upper)
    set_target_properties(tess tess-frontend-tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY_${_upper} "${CMAKE_CURRENT_BINARY_DIR}/coverage/${_config}")
endforeach()
