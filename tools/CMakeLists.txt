add_executable(openfmod-bank openfmod-bank/main.cpp)
target_link_libraries(openfmod-bank PRIVATE OpenFmod::OpenFmod)
set_target_properties(openfmod-bank PROPERTIES CXX_EXTENSIONS OFF)
