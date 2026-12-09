#pragma once
#ifdef BOARD_SDC2
#undef CONFIG_IDF_TARGET_ESP32C3
#undef REG_SPI_BASE
#define REG_SPI_BASE(i) (((i)==2) ? (DR_REG_SPI2_BASE) : (DR_REG_SPI0_BASE - ((i) * 0x1000)))
#endif
