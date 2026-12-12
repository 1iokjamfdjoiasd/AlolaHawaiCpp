# Pokémon Ultra Moon: included by CMake right after Azahar's project() (CMAKE_PROJECT_INCLUDE) in the
# Ultra Moon's own copy of Azahar (PORTE OFICIAL DO SUN & MOON\azahar, build in build_um). Defers adding
# the Ultra Moon target until the whole Azahar tree has been processed. Nothing of the X / Y port.
if (NOT PORTE_UM_HOOK_DONE)
    set(PORTE_UM_HOOK_DONE ON)
    set(PORTE_UM_ROOT "${CMAKE_CURRENT_LIST_DIR}" CACHE INTERNAL "")
    # (12/12) o caminho das pastas do PC de quem compila (C:/Users/<nome>/...) ia para dentro do exe (__FILE__ das mensagens
    # de log e asserts: 643 cópias) e para o log dos jogadores. Vale para todo o Azahar e o porte: os nomes ficam relativos
    # (azahar/src/..., porte_recomp/...). A pasta acima da do porte é cortada inteira
    get_filename_component(PORTE_PASTA_PAI "${CMAKE_CURRENT_LIST_DIR}/.." ABSOLUTE)
    add_compile_options("-ffile-prefix-map=${PORTE_PASTA_PAI}/=" "-ffile-prefix-map=${CMAKE_BINARY_DIR}/=build/")
    cmake_language(DEFER DIRECTORY "${CMAKE_SOURCE_DIR}" CALL include "${PORTE_UM_ROOT}/CMakeLists.txt")
endif()
