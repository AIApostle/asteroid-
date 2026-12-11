cmake_minimum_required(VERSION 3.21)
project(AsteroidDeveloper VERSION 0.1.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)

qt_standard_project_setup()
qt_add_executable(asteroid-developer
    main.cpp
    DeveloperBackend.cpp
    DeveloperBackend.hpp
)
qt_add_resources(asteroid-developer "developer-qml"
    PREFIX "/"
    FILES qml/Main.qml
)
target_link_libraries(asteroid-developer PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2
)
install(TARGETS asteroid-developer RUNTIME DESTINATION bin)

include(CTest)
if(BUILD_TESTING)
    qt_add_executable(asteroid-developer-backend-smoke
        tests/backend_smoke.cpp DeveloperBackend.cpp DeveloperBackend.hpp
    )
    target_link_libraries(asteroid-developer-backend-smoke PRIVATE Qt6::Core)
    add_test(NAME asteroid-developer-backend-smoke
             COMMAND asteroid-developer-backend-smoke ${CMAKE_CURRENT_SOURCE_DIR}/../..)
endif()
