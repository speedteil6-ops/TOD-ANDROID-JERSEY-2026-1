add_library(tod_archive_core STATIC
    game_data.cpp
    main_reader.cpp
    resource_pipeline.cpp
    model_reader.cpp
    animation_reader.cpp
    dxt1_decoder.cpp
    texture_asset_decoder.cpp
    naz_reader.cpp
    vfs.cpp
)

set_target_properties(tod_archive_core PROPERTIES
    CXX_EXTENSIONS NO
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
    POSITION_INDEPENDENT_CODE YES
)
target_compile_features(tod_archive_core PUBLIC cxx_std_17)
target_include_directories(tod_archive_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_options(tod_archive_core PRIVATE -Wall -Wextra -Wpedantic)
