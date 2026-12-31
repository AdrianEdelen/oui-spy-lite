// Host stand-in (test/host only).
#pragma once
#define MMC_GO_IDLE_STATE 0
#define MMC_SEND_STATUS 13
#define MMC_READ_BLOCK_SINGLE 17
#define MMC_READ_BLOCK_MULTIPLE 18
#define MMC_WRITE_BLOCK_SINGLE 24
#define MMC_WRITE_BLOCK_MULTIPLE 25
#define SD_OCR_SDHC_CAP (1 << 30)
