# Shared warning and conformance settings for Shapeword's own targets.
function(shapeword_configure_target target)
    if(MSVC)
        # /w44062: warn when a switch over an enum misses a value (off by default in MSVC).
        target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:/W4;/w44062;/permissive-;/utf-8;/Zc:__cplusplus>")
    else()
        # -ffp-contract=off: no fused multiply-adds, so results match the Windows build bit for bit
        # (GCC and Clang may fuse a * b + c on ARM, and on x86 with FMA).
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic "$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>")
    endif()
endfunction()
