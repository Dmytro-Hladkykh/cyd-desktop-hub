cmake_minimum_required(VERSION 3.16)

set(PROJECT_VER "3.1.1" CACHE STRING "Firmware version")
set(GITHUB_REPO "Dmytro-Hladkykh/cyd-desktop-hub" CACHE STRING "GitHub repo")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(cyd_desktop_hub)
