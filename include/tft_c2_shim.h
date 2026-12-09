#pragma once
#ifdef BOARD_SDC2
#include <soc/soc.h>
#undef REG_SPI_BASE
#define REG_SPI_BASE(i) DR_REG_SPI2_BASE
#ifndef CONFIG_IDF_TARGET_ESP32C3
#define CONFIG_IDF_TARGET_ESP32C3 1
#endif
#endif
