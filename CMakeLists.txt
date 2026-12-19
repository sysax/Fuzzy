cmake_minimum_required(VERSION 3.24)

project(FuzzyCloud VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.11 REQUIRED COMPONENTS Core Test Sql Network Gui)

# El llavero de Linux usa el bus de sesión (org.freedesktop.secrets). Solo se
# pide en plataformas Unix: Windows y macOS tienen llavero nativo.
if(UNIX AND NOT APPLE)
    find_package(Qt6 6.11 REQUIRED COMPONENTS DBus)
endif()

qt_standard_project_setup(REQUIRES 6.11)

include(CTest)

add_subdirectory(fuzzy_core)

option(FUZZY_BUILD_DESKTOP "Compila el esqueleto del escritorio" ON)
if(FUZZY_BUILD_DESKTOP)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Quick QuickControls2)
    add_subdirectory(fuzzy_desktop)
endif()

option(FUZZY_BUILD_MOBILE "Compila la app del teléfono (fase 8)" ON)
if(FUZZY_BUILD_MOBILE)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Quick QuickControls2 Network)
    add_subdirectory(fuzzy_mobile)
endif()

option(FUZZY_BUILD_ADMIN "Compila la CLI de operador (fase 10)" ON)
if(FUZZY_BUILD_ADMIN)
    add_subdirectory(fuzzy_admin)
endif()
