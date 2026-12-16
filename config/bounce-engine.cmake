# The engine is its own repository, pinned here by commit. To upgrade, change GIT_TAG and
# review tools/benchmark/run.py --check in the same commit.
# To build a local checkout instead, set FETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE to its path.
include(FetchContent)
FetchContent_Declare(
  bounce_engine
  GIT_REPOSITORY https://github.com/BapsiB/bounce-engine.git
  GIT_TAG 3abd154420c43b8431ce04c1d746372123510f3c
)
if(FETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE)
  message(WARNING "Building an unpinned bounce-engine from "
    "'${FETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE}'. Unset FETCHCONTENT_SOURCE_DIR_BOUNCE_ENGINE "
    "to return to the pinned commit.")
endif()
FetchContent_MakeAvailable(bounce_engine)
