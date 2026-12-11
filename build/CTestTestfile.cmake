# CMake generated Testfile for 
# Source directory: /home/claude/counterwave
# Build directory: /home/claude/counterwave/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test([=[cpp_unit_and_integration]=] "/home/claude/counterwave/build/counterwave_tests")
set_tests_properties([=[cpp_unit_and_integration]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/claude/counterwave/CMakeLists.txt;73;add_test;/home/claude/counterwave/CMakeLists.txt;0;")
add_test([=[python_independent_reference]=] "/usr/local/bin/python3" "-I" "/home/claude/counterwave/reference_python/verify_reference.py" "/home/claude/counterwave/build/cw_refdump" "/home/claude/counterwave/build/refdump")
set_tests_properties([=[python_independent_reference]=] PROPERTIES  _BACKTRACE_TRIPLES "/home/claude/counterwave/CMakeLists.txt;77;add_test;/home/claude/counterwave/CMakeLists.txt;0;")
