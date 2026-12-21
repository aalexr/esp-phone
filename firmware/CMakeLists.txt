cmake_minimum_required(VERSION 3.22)

# Build profiles (real board, QEMU, Wokwi) are chosen by ./phone.sh, which passes the
# matching SDKCONFIG_DEFAULTS list. Plain `idf.py build` uses sdkconfig.defaults only.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp_phone)
