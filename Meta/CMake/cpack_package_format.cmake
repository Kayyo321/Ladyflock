# Runs while CPack packages, once the files of the package are staged. A Linux package and the Windows installer say which
# kind they are, so that the browser in them can tell how to update it: the same build can also end up in an archive.
if (CPACK_GENERATOR STREQUAL "INNOSETUP")
    # Inno Setup stages each component in a directory of its own, in the relocatable layout of the archives.
    set(marker "${CPACK_TEMPORARY_DIRECTORY}/ladybird_Runtime/${CPACK_LADYBIRD_RESOURCE_DIRECTORY}/package-format")
else()
    set(marker "${CPACK_TEMPORARY_DIRECTORY}/Browser${CPACK_PACKAGING_INSTALL_PREFIX}/${CPACK_LADYBIRD_RESOURCE_DIRECTORY}/package-format")
endif()
cmake_path(GET marker PARENT_PATH marker_directory)
if (NOT IS_DIRECTORY "${marker_directory}")
    message(FATAL_ERROR "The staged package has no resource directory at ${marker_directory}")
endif()
file(WRITE "${marker}" "${CPACK_GENERATOR}\n")
file(CHMOD "${marker}" PERMISSIONS OWNER_READ OWNER_WRITE GROUP_READ WORLD_READ)
