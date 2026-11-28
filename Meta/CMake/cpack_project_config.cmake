# The archives keep a relocatable layout of Ladybird's components, while the Linux packages install into a fixed
# directory and group the components into the browser package and its debug symbols package.
if (CPACK_GENERATOR MATCHES "^(DEB|RPM)$")
    set(CPACK_PACKAGING_INSTALL_PREFIX "${CPACK_LADYBIRD_PACKAGE_INSTALL_PREFIX}")
    set(CPACK_PACKAGE_RELOCATABLE OFF)
    set(CPACK_COMPONENT_LADYBIRD_RUNTIME_GROUP Browser)
    set(CPACK_COMPONENT_LADYBIRD_SYSTEMINTEGRATION_GROUP Browser)
    set(CPACK_COMPONENT_LADYBIRD_SYSTEMSYMBOLS_GROUP DebugSymbols)
    set(CPACK_PRE_BUILD_SCRIPTS "${CMAKE_CURRENT_LIST_DIR}/cpack_package_format.cmake")
endif()

# The Windows installer keeps the relocatable layout of the archives under its own folder, and carries the browser alone.
# Its AppId stays the same for every release, which is what lets a newer installer update an older installation.
if (CPACK_GENERATOR STREQUAL "INNOSETUP")
    set(CPACK_PACKAGE_NAME "Ladyflock")
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "Ladyflock")
    set(CPACK_PACKAGE_INSTALL_REGISTRY_KEY "Ladyflock")
    set(CPACK_PACKAGE_EXECUTABLES "Ladyflock;Ladyflock")
    set(CPACK_INNOSETUP_ARCHITECTURE x64)
    set(CPACK_INNOSETUP_PROGRAM_MENU_FOLDER ".")
    set(CPACK_INNOSETUP_IGNORE_LICENSE_PAGE ON)
    set(CPACK_INNOSETUP_ALLOW_CUSTOM_DIRECTORY OFF)
    set(CPACK_INNOSETUP_USE_MODERN_WIZARD ON)
    set(CPACK_INNOSETUP_RUN_EXECUTABLES Ladyflock)
    set(CPACK_INNOSETUP_ICON_FILE "${CPACK_LADYFLOCK_WINDOWS_ICON}")
    set(CPACK_INNOSETUP_SETUP_AppId "io.github.kayyo321.Ladyflock")
    set(CPACK_INNOSETUP_SETUP_AppPublisher "Ladyflock")
    set(CPACK_INNOSETUP_SETUP_AppPublisherURL "https://github.com/Kayyo321/Ladyflock")
    set(CPACK_INNOSETUP_SETUP_PrivilegesRequired "lowest")
    set(CPACK_INNOSETUP_SETUP_UninstallDisplayName "Ladyflock")
    set(CPACK_INNOSETUP_SETUP_UninstallDisplayIcon "{app}\\bin\\Ladyflock.exe")
    set(CPACK_INNOSETUP_SETUP_CloseApplications "yes")
    set(CPACK_COMPONENT_LADYBIRD_RUNTIME_REQUIRED ON)
    set(CPACK_COMPONENT_LADYBIRD_RUNTIME_HIDDEN ON)
    set(CPACK_PRE_BUILD_SCRIPTS "${CMAKE_CURRENT_LIST_DIR}/cpack_package_format.cmake")
endif()

# A Linux package targets the ABI of the distribution that built it, so its version names that distribution version:
# Debian packages like Ubuntu's backports do, RPM packages with the dist tag of rpmbuild. Builds for several versions
# of a distribution can then share a repository, and upgrading the distribution also moves Ladybird to the build for it.
if (CPACK_GENERATOR STREQUAL "DEB")
    if (NOT CPACK_DEBIAN_PACKAGE_MAINTAINER MATCHES "^[^<> \t\r\n][^<>\r\n]* <[^<>()@/: \t\r\n]+@[A-Za-z0-9-]+(\\.[A-Za-z0-9-]+)+>$")
        message(FATAL_ERROR "Set LADYFLOCK_DEBIAN_MAINTAINER to the Debian maintainer's name and email, in the form Name <email>.")
    endif()
    file(STRINGS /etc/os-release os_release REGEX "^(ID|VERSION_ID)=")
    foreach (line IN LISTS os_release)
        if (line MATCHES "^(ID|VERSION_ID)=\"?([^\"]*)\"?$")
            set(os_release_${CMAKE_MATCH_1} "${CMAKE_MATCH_2}")
        endif()
    endforeach()
    set(CPACK_DEBIAN_PACKAGE_RELEASE "1~${os_release_ID}${os_release_VERSION_ID}")
    set(CPACK_DEBIAN_DEBUGSYMBOLS_PACKAGE_DEPENDS
        "ladyflock (= ${CPACK_PACKAGE_VERSION}-${CPACK_DEBIAN_PACKAGE_RELEASE})")
endif()
