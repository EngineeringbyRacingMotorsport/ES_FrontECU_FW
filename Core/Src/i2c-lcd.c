
/** Put this in the src folder **/

#include "i2c-lcd.h"
extern I2C_HandleTypeDef hi2c2;  // change your handler here accordingly

#define SLAVE_ADDRESS_LCD 0x4E // change this according to ur setup

#define LCD_I2C_TIMEOUT_MS 2   // Una trama de 4 bytes triga <1 ms: si la pantalla no respon, no esperem 100 ms

static uint8_t lcd_fault = 0;  // Primer error d'I2C: deixem d'escriure fins que lcd_recover() la reinicialitzi

static void lcd_write(uint8_t *data, uint16_t len)
{
	if (lcd_fault) return;
	if (HAL_I2C_Master_Transmit(&hi2c2, SLAVE_ADDRESS_LCD, data, len, LCD_I2C_TIMEOUT_MS) != HAL_OK)
	{
		lcd_fault = 1;
	}
}

// Després d'un error, prova un cop per segon si la pantalla torna a respondre i la reinicialitza
void lcd_recover(void)
{
	static uint32_t last_try = 0;

	if (!lcd_fault || (HAL_GetTick() - last_try) < 1000) return;
	last_try = HAL_GetTick();

	if (HAL_I2C_IsDeviceReady(&hi2c2, SLAVE_ADDRESS_LCD, 1, LCD_I2C_TIMEOUT_MS) == HAL_OK)
	{
		lcd_init();   // Bloqueja ~130 ms, però només un cop quan la pantalla torna
	}
}

void lcd_send_cmd (char cmd)
{
  char data_u, data_l;
	uint8_t data_t[4];
	data_u = (cmd&0xf0);
	data_l = ((cmd<<4)&0xf0);
	data_t[0] = data_u|0x0C;  //en=1, rs=0
	data_t[1] = data_u|0x08;  //en=0, rs=0
	data_t[2] = data_l|0x0C;  //en=1, rs=0
	data_t[3] = data_l|0x08;  //en=0, rs=0
	lcd_write(data_t, 4);
}


void lcd_send_data (char data)
{
	char data_u, data_l;
	uint8_t data_t[4];
	data_u = (data&0xf0);
	data_l = ((data<<4)&0xf0);
	data_t[0] = data_u|0x0D;  //en=1, rs=1
	data_t[1] = data_u|0x09;  //en=0, rs=1
	data_t[2] = data_l|0x0D;  //en=1, rs=1
	data_t[3] = data_l|0x09;  //en=0, rs=1
	lcd_write(data_t, 4);
}

/**
 * @brief Deja la pantalla lcd en blanco, enviando 100 espacios en blanco. 
 * 
 * @param data void
 * 
 */
void lcd_clear (void)
{
	lcd_send_cmd (0x00);
	for (int i=0; i<100; i++)
	{
		lcd_send_data (' ');
	}
}

/* Funció auxiliar per enviar només 4 bits (un nibble) */
static void lcd_send_cmd_half(char cmd)
{
    char data_u;
    uint8_t data_t[2];
    data_u = (cmd & 0xF0);
    data_t[0] = data_u | 0x0C; // en=1, rs=0, backlight=1
    data_t[1] = data_u | 0x08; // en=0, rs=0, backlight=1
    lcd_write(data_t, 2);
}

void lcd_init(void)
{
    lcd_fault = 0;   // Tornem a provar: si la pantalla no respon, el primer error la desactiva de nou

    // Esperar >40ms des de la posada en marxa de la VCC (segons datasheet HD44780)
    HAL_Delay(50);

    // Secuència de Reset en mode 8-bits (enviant un sol nibble 0x30)
    lcd_send_cmd_half(0x30);
    HAL_Delay(5);
    lcd_send_cmd_half(0x30);
    HAL_Delay(1);
    lcd_send_cmd_half(0x30);
    HAL_Delay(10);

    // Canvi definitiu a mode 4 bits
    lcd_send_cmd_half(0x20);
    HAL_Delay(10);

    // A partir d'aquí ja es poden enviar 2 nibbles per comanda
    lcd_send_cmd(0x28); // 4-bit mode, 2/4 línies, matriu 5x8
    HAL_Delay(1);
    lcd_send_cmd(0x08); // Display OFF
    HAL_Delay(1);
    lcd_clear();        // Display Clear
    HAL_Delay(2);
    lcd_send_cmd(0x06); // Entry mode set (incrementa cursor)
    HAL_Delay(1);
    lcd_send_cmd(0x0C); // Display ON, Cursor OFF, Blink OFF
    HAL_Delay(1);
}

void lcd_send_string (char *str)
{
	while (*str) lcd_send_data (*str++);
}
