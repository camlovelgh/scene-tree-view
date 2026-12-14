cmake_minimum_required(VERSION 3.22)
project(scene-anchor-tests CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 REQUIRED COMPONENTS Core Widgets)
add_executable(
  test_tree_store
  test_tree_store.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/tree_store.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/projection.cpp
)
target_link_libraries(test_tree_store PRIVATE Qt6::Core)

enable_testing()
add_test(NAME tree_store COMMAND test_tree_store)

add_executable(test_remove_confirmation test_remove_confirmation.cpp)
target_link_libraries(test_remove_confirmation PRIVATE Qt6::Widgets)
add_test(NAME remove_confirmation COMMAND test_remove_confirmation -platform minimal)

add_executable(test_scene_rows test_scene_rows.cpp)
target_link_libraries(test_scene_rows PRIVATE Qt6::Widgets)
add_test(NAME scene_rows COMMAND test_scene_rows -platform minimal)
