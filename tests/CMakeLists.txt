add_executable(unit unit.cpp)
target_link_libraries(unit PRIVATE rsconsumer_core)
add_test(NAME unit COMMAND unit)

# Every case writes a small library, runs the real program on it and looks at
# the exit code and the kinds of findings.
add_executable(cases cases.cpp)
target_link_libraries(cases PRIVATE rsconsumer_core)
set(linux_only)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  # Elsewhere the file system usually ignores case and the package is found.
  set(linux_only wrong_config_name)
endif()
foreach(name IN ITEMS ${linux_only}
    healthy healthy_static_dependency healthy_header_only healthy_components
    healthy_overwrites_dir healthy_install_code healthy_unreached_umbrella
    missing_header generated_header_missing wrong_include_path private_header_missing
    forgotten_dependency find_module_not_installed dependency_not_here
    build_path_leak leak_in_skipped_branch source_header_leak fixed_prefix fixed_prefix_allowed fixed_prefix_in_config
    include_dir_missing no_include_dir_first_run wrong_config_folder package_in_nested_prefix
    broken_config config_without_targets no_config_file library_by_bare_name one_bad_target
    private_library_forgotten hook_for_the_user sibling_library_forgotten
    split_library other_export_set_forgotten header_of_a_source_left_behind
    no_header_installed only_header_not_installed
    documented_header_missing documented_header_forgotten macro_forgotten standard_forgotten header_left_behind
    folder_left_behind sandbox_is_private generated_header_documented
    static_build_only build_type_ignored
    external_header adapter_same_name absolute_destination install_option_off no_package broken_build
    headers_alone prefix_mode prefix_with_space source_untouched)
  add_test(NAME case.${name} COMMAND cases $<TARGET_FILE:rsconsumer> ${name})
  set_tests_properties(case.${name} PROPERTIES TIMEOUT 300)
endforeach()
