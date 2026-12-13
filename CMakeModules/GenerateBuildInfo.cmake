macro(generate_build_info)
    find_package(Git QUIET)

    # Gets a UTC timstamp and sets the provided variable to it
    function(get_timestamp _var)
        string(TIMESTAMP timestamp UTC)
        set(${_var} "${timestamp}" PARENT_SCOPE)
    endfunction()
    get_timestamp(BUILD_DATE)

    list(APPEND CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/externals/cmake-modules")

    if (EXISTS "${CMAKE_SOURCE_DIR}/GIT-COMMIT" AND EXISTS "${CMAKE_SOURCE_DIR}/GIT-TAG")
        file(READ "${CMAKE_SOURCE_DIR}/GIT-COMMIT" GIT_REV_RAW LIMIT 64)
        string(STRIP "${GIT_REV_RAW}" GIT_REV)
        string(SUBSTRING "${GIT_REV_RAW}" 0 9 GIT_DESC)
        set(GIT_BRANCH "HEAD")
    elseif (EXISTS "${CMAKE_SOURCE_DIR}/.git/objects")
        # Find the package here with the known path so that the GetGit commands can find it as well
        find_package(Git QUIET PATHS "${GIT_EXECUTABLE}")

        # only use Git to check revision info when source is obtained via Git
        include(GetGitRevisionDescription)
        get_git_head_revision(GIT_REF_SPEC GIT_REV)
        git_describe(GIT_DESC --always --long --dirty)
        git_branch_name(GIT_BRANCH)
    else()
        # self-packed archive?
        set(GIT_REV "UNKNOWN")
        set(GIT_DESC "UNKNOWN")
        set(GIT_BRANCH "UNKNOWN")
    endif()
    string(SUBSTRING "${GIT_REV}" 0 7 GIT_SHORT_REV)

    # Set build version
    set(REPO_NAME "")
    set(BUILD_VERSION "0")
    set(BUILD_FULLNAME "${GIT_SHORT_REV}")
    if (DEFINED ENV{CI} AND DEFINED ENV{GITHUB_ACTIONS})
        if ($ENV{GITHUB_REF_TYPE} STREQUAL "tag")
            set(GIT_TAG $ENV{GITHUB_REF_NAME})
        endif()
    elseif (EXISTS "${CMAKE_SOURCE_DIR}/GIT-COMMIT" AND EXISTS "${CMAKE_SOURCE_DIR}/GIT-TAG")
        file(READ "${CMAKE_SOURCE_DIR}/GIT-TAG" GIT_TAG)
        string(STRIP ${GIT_TAG} GIT_TAG)
    endif()

    if (DEFINED GIT_TAG AND NOT "${GIT_TAG}" STREQUAL "unknown")
        set(BUILD_VERSION "${GIT_TAG}")
        set(BUILD_FULLNAME "${BUILD_VERSION}")
    endif()
    # AzaharX owns its release identity independently of upstream Git tags.
    set(_azaharx_version_header "${CMAKE_SOURCE_DIR}/src/citra_qt/azaharx_version.h")
    if(EXISTS "${_azaharx_version_header}")
        file(STRINGS "${_azaharx_version_header}" _azaharx_version_line
             REGEX "^#define AZAHARX_RELEASE_VERSION ")
        string(REGEX MATCH "[0-9]+\\.[0-9]+\\.[0-9]+" AZAHARX_RELEASE_VERSION "${_azaharx_version_line}")
        if(NOT AZAHARX_RELEASE_VERSION)
            message(FATAL_ERROR "Invalid AzaharX release version")
        endif()
        set(BUILD_VERSION "${AZAHARX_RELEASE_VERSION}")
        set(BUILD_FULLNAME "${AZAHARX_RELEASE_VERSION}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_azaharx_version_header}")
    endif()
endmacro()
