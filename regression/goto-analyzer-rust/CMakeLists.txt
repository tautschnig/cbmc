# These tests compile Rust with Kani (https://github.com/model-checking/kani)
# and only run if a Kani installation is found: set KANI_HOME, or install
# Kani 0.68.0 (`cargo install --locked kani-verifier && cargo kani setup`).
if(DEFINED ENV{KANI_HOME})
    set(kani_home "$ENV{KANI_HOME}")
else()
    set(kani_home "$ENV{HOME}/.kani/kani-0.68.0")
endif()

if(EXISTS "${kani_home}/bin/kani-compiler" AND NOT WIN32)
    add_test_pl_tests(
        "${CMAKE_CURRENT_SOURCE_DIR}/chain.sh $<TARGET_FILE:goto-cc> $<TARGET_FILE:goto-analyzer> ${kani_home}"
    )
else()
    message(STATUS "Kani not found in ${kani_home}: not running goto-analyzer-rust")
endif()
