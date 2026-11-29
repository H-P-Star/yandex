cmake_minimum_required(VERSION 3.24)
project(MusicQuickPlay LANGUAGES CXX RC)

add_executable(MusicQuickPlay WIN32
    src/main.cpp
    src/music.cpp
    src/app.rc
)
target_compile_features(MusicQuickPlay PRIVATE cxx_std_20)
set_target_properties(MusicQuickPlay PROPERTIES CXX_EXTENSIONS OFF)
target_include_directories(MusicQuickPlay PRIVATE src)
target_compile_definitions(MusicQuickPlay PRIVATE UNICODE _UNICODE NOMINMAX _WIN32_WINNT=0x0A00)
target_link_libraries(MusicQuickPlay PRIVATE comctl32 comdlg32 ole32 oleaut32 shell32 advapi32 uuid)

if(MSVC)
    set_property(TARGET MusicQuickPlay PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(MusicQuickPlay PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8;/W4;/permissive->")
    target_link_options(MusicQuickPlay PRIVATE /MANIFEST:NO)
elseif(MINGW)
    target_compile_options(MusicQuickPlay PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra;-Wpedantic>")
    target_link_options(MusicQuickPlay PRIVATE -municode -static)
endif()
