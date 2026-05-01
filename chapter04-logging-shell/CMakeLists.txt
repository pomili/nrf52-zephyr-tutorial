cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(chapter04_logging_shell)
target_sources(app PRIVATE src/main.c)
