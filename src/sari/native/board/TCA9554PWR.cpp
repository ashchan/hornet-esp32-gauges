#include "TCA9554PWR.h"
#include <stdlib.h>

uint8_t I2C_Read_EXIO(uint8_t REG) {
  Wire.beginTransmission(TCA9554_ADDRESS);
  Wire.write(REG);
  uint8_t result = Wire.endTransmission();
  if (result != 0) { printf("Data Transfer Failure !!!\r\n"); abort(); }
  if (Wire.requestFrom(TCA9554_ADDRESS, 1) != 1) abort();
  return Wire.read();
}

uint8_t I2C_Write_EXIO(uint8_t REG, uint8_t Data) {
  Wire.beginTransmission(TCA9554_ADDRESS);
  Wire.write(REG);
  Wire.write(Data);
  uint8_t result = Wire.endTransmission();
  if (result != 0) { printf("Data write failure!!!\r\n"); abort(); }
  return 0;
}

void Mode_EXIO(uint8_t Pin, uint8_t State) {
  uint8_t bitsStatus = I2C_Read_EXIO(TCA9554_CONFIG_REG);
  uint8_t Data = (0x01 << (Pin - 1)) | bitsStatus;
  (void)State;
  uint8_t result = I2C_Write_EXIO(TCA9554_CONFIG_REG, Data);
  if (result != 0) printf("I/O Configuration Failure !!!\r\n");
}

void Mode_EXIOS(uint8_t PinState) {
  uint8_t result = I2C_Write_EXIO(TCA9554_CONFIG_REG, PinState);
  if (result != 0) printf("I/O Configuration Failure !!!\r\n");
}

uint8_t Read_EXIO(uint8_t Pin) {
  uint8_t inputBits = I2C_Read_EXIO(TCA9554_INPUT_REG);
  return (inputBits >> (Pin - 1)) & 0x01;
}

uint8_t Read_EXIOS(uint8_t REG) { return I2C_Read_EXIO(REG); }

void Set_EXIO(uint8_t Pin, uint8_t State) {
  if (State < 2 && Pin < 9 && Pin > 0) {
    uint8_t bitsStatus = Read_EXIOS(TCA9554_OUTPUT_REG);
    uint8_t Data = State == 1 ? (uint8_t)((0x01 << (Pin - 1)) | bitsStatus)
                              : (uint8_t)((~(0x01 << (Pin - 1))) & bitsStatus);
    uint8_t result = I2C_Write_EXIO(TCA9554_OUTPUT_REG, Data);
    if (result != 0) printf("Failed to set GPIO!!!\r\n");
  } else {
    printf("Parameter error, please enter the correct parameter!\r\n");
  }
}

void Set_EXIOS(uint8_t PinState) {
  uint8_t result = I2C_Write_EXIO(TCA9554_OUTPUT_REG, PinState);
  if (result != 0) printf("Failed to set GPIO!!!\r\n");
}

void Set_Toggle(uint8_t Pin) { Set_EXIO(Pin, (bool)!Read_EXIO(Pin)); }

void TCA9554PWR_Init(uint8_t PinState) { Mode_EXIOS(PinState); }
