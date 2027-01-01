#ifndef __JZ_SPI_DEV_H__
#define __JZ_SPI_DEV_H__

int jz_spidev_read(int addr, char addr_size, int *value, char value_size);
int jz_spidev_write(int addr, char addr_size, int value, char value_size);

int jz_spidev_init(void);
void jz_spidev_exit(void);

#endif /*__JZ_SPI_DEV_H__*/
