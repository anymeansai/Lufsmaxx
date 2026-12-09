add_library(monocypher STATIC
    monocypher/monocypher.c
    monocypher/monocypher-ed25519.c)
target_include_directories(monocypher PUBLIC monocypher)
set_target_properties(monocypher PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
