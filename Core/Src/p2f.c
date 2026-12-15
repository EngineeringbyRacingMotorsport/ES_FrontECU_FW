#include "p2f.h"
#include <stdio.h>
#include <string.h>
#include "i2c-lcd.h"

#define DISPLAY_ROW_PERIOD_MS 70   // 3 files -> pantalla completa cada ~210 ms

static uint8_t  switch_state_r = 0;                    // Estat en el que es troba el r2d
static uint32_t temp_R2D = 0;
volatile int32_t dbg_percR, dbg_percL, dbg_diff;
volatile uint8_t dbg_implaus, dbg_rest, dbg_fault, dbg_brake, dbg_state;
void PLC(volatile DICCP_t *DICCP)
{
	if(DICCP->SpSDCbms == 1)
	{ HAL_GPIO_WritePin(GPIOB, FfINTebms_Pin, GPIO_PIN_SET); }
	else
	{ HAL_GPIO_WritePin(GPIOB, FfINTebms_Pin, GPIO_PIN_RESET); }
}
void APPS(volatile DICCF_t *DICCF, volatile DICCP_t *DICCP){
	/*------------CALIBRACIÓ I LÍMITS-----------*/
	const int32_t Lpotmin = 1260;
	const int32_t Lpotmax = 2850;
	const int32_t Rpotmin = 1600;
	const int32_t Rpotmax = 3190;
	const int32_t FAULT_LOW  = 200;		// ADC per sota d'aquest valor = sensor tallat o en curtcircuit (AJUSTAR amb el datasheet del pedal)
	const int32_t FAULT_HIGH = 3900;	// ADC per sobre d'aquest valor = sensor tallat o en curtcircuit (AJUSTAR)
	const int32_t MAX_DIFF = 10;		// % màxim de diferència entre els dos pedals
	const int32_t PEDAL_REST = 5;		// % per sota del qual es considera el pedal deixat anar
	const uint32_t T_IMPLAUS_MS = 100;	// ms que pot durar la diferència abans de tallar el par

	const int32_t BRAKE_ON       = 300;	// ADC del fre a partir del qual es considera accionat (AJUSTAR amb el sensor real)
	const int32_t APPS_BRAKE_MAX = 25;	// % de pedal amb fre accionat a partir del qual es talla el par

	/*------------ESTAT (es conserva entre crides)-----------*/
	static uint8_t  switch_state_a = 0;	// 0 = SENSE PAR (estat inicial), 1 = comprovant plausibilitat, 2 = PAR PERMÈS
	static uint32_t APPS_temp = 0;		// Instant (ms) en què ha començat la diferència

	/*------------LECTURES-----------*/
	uint32_t now = HAL_GetTick();
	int32_t RPotX = DICCF->FfANLRpot;
	int32_t LPotX = DICCF->FfANLLpot;

	// Percentatge de cada pedal (0..100), tot en enters i sense truncar el divisor
	int32_t Perc_Pright = ((RPotX - Rpotmin) * 100) / (Rpotmax - Rpotmin);
	int32_t Perc_Pleft  = ((LPotX - Lpotmin) * 100) / (Lpotmax - Lpotmin);
	if (Perc_Pright < 0)   Perc_Pright = 0;
	if (Perc_Pright > 100) Perc_Pright = 100;
	if (Perc_Pleft < 0)    Perc_Pleft = 0;
	if (Perc_Pleft > 100)  Perc_Pleft = 100;

	int32_t diffperc = Perc_Pright - Perc_Pleft;
	if (diffperc < 0) diffperc = -diffperc;

	uint8_t sensor_fault = (RPotX < FAULT_LOW || RPotX > FAULT_HIGH || LPotX < FAULT_LOW || LPotX > FAULT_HIGH);
	uint8_t implausible  = (diffperc > MAX_DIFF);
	uint8_t pedals_rest  = (Perc_Pright <= PEDAL_REST && Perc_Pleft <= PEDAL_REST);
	uint8_t brake_implaus = (DICCF->FfANLbrake >= BRAKE_ON) && (Perc_Pright > APPS_BRAKE_MAX || Perc_Pleft > APPS_BRAKE_MAX);

	/*------------MÀQUINA D'ESTATS-----------*/
	switch(switch_state_a)
	{
	// Sense par: només es torna a permetre si els sensors són bons, plausibles i els pedals estan deixats anar.
	case 0:
		if (!sensor_fault && !implausible && pedals_rest){
			switch_state_a = 2;
		}
		break;

		// Normal: es permet el par.
	case 2:
		if (sensor_fault || brake_implaus){
			switch_state_a = 0;
		}
		else if (implausible){
			APPS_temp = now;		// Comença a comptar el temps de diferència
			switch_state_a = 1;
		}
		break;

		// Comprovant: la diferència ha de desaparèixer abans de T_IMPLAUS_MS.
	case 1:
		if (sensor_fault || brake_implaus){
			switch_state_a = 0;
		}
		else if (!implausible){
			switch_state_a = 2;		// Era soroll passatger
		}
		else if ((now - APPS_temp) >= T_IMPLAUS_MS){
			switch_state_a = 0;		// Diferència sostinguda: es talla el par
		}
		break;

	default:
		switch_state_a = 0;
		break;
	}

	/*------------SORTIDES-----------*/
	if (switch_state_a == 0)
	{
		DICCP->FpERRapps = 0;
		DICCP->FpANLRpot = 0;
		DICCP->FpANLLpot = 0;
	}
	else
	{
		// Estats 1 i 2: el par encara està permès
		DICCP->FpERRapps = 1;
	}
	dbg_percR = Perc_Pright;  dbg_percL = Perc_Pleft;  dbg_diff = diffperc;
	dbg_implaus = implausible; dbg_rest = pedals_rest;
	dbg_fault = sensor_fault;  dbg_brake = brake_implaus;
	dbg_state = switch_state_a;
}
void R2D(volatile DICCF_t *DICCF, volatile DICCP_t *DICCP){
	/*------------VARIABLES R2D-----------*/
	// Temps (en ms) en què entrem a STEP2

	switch (switch_state_r)							// Màquina d'estats finits per la seqüència Ready To Drive
	{
	// Condicions per passar d'inicial a STEP1: fre premut (DICCF->FfANLbrake >= 300), SDC actiu (SDC != 0), botó R2D premut (DICCP->FpINTr2d != 0),
	//Air positiu OK (DICCP->FpINTtsoff != 0) i sense error d'APPS (!error_apps)
	case 0:
		if (DICCP->FpANLbrake >= 5 /*&& DICCP-> DpSDC == 1*/ && DICCP->FpINTr2d == 1 && DICCP->ApTHRhv == 1 && DICCP->FpERRapps == 1){
			switch_state_r = 1;
		}
		break;

		// En STEP1 exigim: Fre continua premut, SDC actiu, botó alliberat (!DICCP->FpINTr2d), air positiu OK i sense error APPS
	case 1:
		if (DICCP->FpANLbrake >= 5 /*&& DICCP-> DpSDC == 1*/ && DICCP->FpINTr2d != 1 && DICCP->ApTHRhv == 1 && DICCP->FpERRapps == 1)
		{
			temp_R2D = HAL_GetTick();																															// HAL_GetTick() dona el nombre de mil·lisegons des de HAL_Init() (és un contador global de temps del sistema incrementat per l'interrupt de SysTick).
			switch_state_r = 2;																																	// Passem a STEP2 (finestra d'espera de 2 segons)
		}
		else if (/*DICCP-> DpSDC == 0 ||*/ DICCP-> ApTHRhv == 0){ 																								// Si es perd SDC, air positiu o hi ha error d'APPS, tornem a l'estat inicial
			switch_state_r = 0;
		}
		break;

		// En STEP2: SDC actiu, botó segueix alliberat, air positiu OK, sense error APPS i han passat com a mínim 2000 ms (2 s) des de temp_R2D
	case 2:
		if (DICCP->FpANLbrake >= 5 /*&& DICCP-> DpSDC == 1*/ && DICCP->ApTHRhv == 1 && (HAL_GetTick() - temp_R2D) >= 2000 && DICCP->FpERRapps == 1){			// Aquí, determinem el temps que s'ha avançat respecte el punt inicial
			switch_state_r = 3;																																	// Si es compleix tot això, passem a STEP3
		}
		else if (/*DICCP-> DpSDC == 0 ||*/ DICCP->ApTHRhv == 0 || DICCP->FpANLbrake < 5)	{																	// Qualsevol pèrdua de SDC, air positiu o error APPS ens fa tornar a inicial
			switch_state_r = 0;
		}
		break;

		// En Ready To Drive, vigilem contínuament que: SDC segueixi actiu, air positiu OK i sense error d'APPS
	case 3:
		if (/*DICCP-> DpSDC == 0 ||*/ DICCP->ApTHRhv == 0 || DICCP->FpERRapps == 0){
			switch_state_r = 0;
		}
		break;
	}

	// Sortides segons l'estat
	if (switch_state_r == 0 || switch_state_r == 1)
	{
		HAL_GPIO_WritePin(GPIOC, FfINTbuzz_Pin, GPIO_PIN_RESET); 			//Estat buzzer en repòs
		DICCP-> FpDIGr2d = 0;
	}
	else if (switch_state_r == 2)
	{
		HAL_GPIO_WritePin(GPIOC, FfINTbuzz_Pin, GPIO_PIN_SET);				//Estat buzzer actiu
		DICCP-> FpDIGr2d = 0;
	}
	else
	{
		HAL_GPIO_WritePin(GPIOC, FfINTbuzz_Pin, GPIO_PIN_RESET);			//Estat buzzer en repòs
		DICCP-> FpDIGr2d = 1;
	}
}
void Display(volatile DICCF_t *DICCF, volatile DICCP_t *DICCP){
	char buffer[21];

	// Variables per al latch de l'error APPS
	static uint32_t latch_start_time = 0;

	// Variables per al parpalleig a 2 Hz de la barra de temperatura
	static uint32_t blink_timer = 0;
	static uint8_t blink_state = 1;

	// Actualització del parpalleig (cada 250 ms canvia l'estat -> 2 Hz)
	if (HAL_GetTick() - blink_timer >= 250) {
		blink_state = !blink_state;
		blink_timer = HAL_GetTick();
	}

	// El latch d'APPS s'avalua a cada passada, encara que la pantalla no es refresqui
	uint8_t apps_latched = (DICCP->FpERRapps == 0 && (latch_start_time = HAL_GetTick(), 1)) ||
			((HAL_GetTick() - latch_start_time) < 4000);

	// L'I2C és bloquejant: escrivim una sola fila cada DISPLAY_ROW_PERIOD_MS perquè
	// APPS/R2D/CAN no esperin la pantalla (pantalla completa cada ~200 ms)
	static uint32_t last_row_time = 0;
	static uint8_t  row = 0;

	if ((HAL_GetTick() - last_row_time) < DISPLAY_ROW_PERIOD_MS) return;
	last_row_time = HAL_GetTick();

	lcd_recover();

	switch (row)
	{
	case 0:
		// ---------------- FILA 0 ----------------
		lcd_send_cmd(0x80 | 0x00);
		sprintf(buffer, "B%02uC", DICCP->BpANLmaxt);
		lcd_send_string(buffer);

		lcd_send_cmd(0x80 | (0x00 + 5));
		sprintf(buffer, "%03ukm/h", DICCP->FpANLNspeed);
		lcd_send_string(buffer);

		lcd_send_cmd(0x80 | (0x00 + 14));
		sprintf(buffer, "%05.2fV", DICCP->FpANLlv*0.2f);
		lcd_send_string(buffer);
		break;

	case 1:
		// ---------------- FILA 1 ----------------
		lcd_send_cmd(0x80 | 0x40);
		sprintf(buffer, "I%02uC", DICCP->IpANLmaxt);
		lcd_send_string(buffer);

		lcd_send_cmd(0x80 | (0x40 + 5));
		sprintf(buffer, "%3uA", DICCP->BpANLbatc);
		lcd_send_string(buffer);

		lcd_send_cmd(0x80 | (0x40 + 17));
		// Quan es superin els 4 segons de l'error, esborrem escrivint espais
		lcd_send_string(apps_latched ? "APP" : "   ");
		break;

	default:
		// ---------------- FILA 2 ----------------
		lcd_send_cmd(0x80 | 0x14);
		sprintf(buffer, "M%02uC", DICCP->MpANLmaxt);
		lcd_send_string(buffer);

		lcd_send_cmd(0x80 | (0x14 + 7));
		sprintf(buffer, "%uV", DICCP->BpANLbatv);
		lcd_send_string(buffer);
		break;
	}
	row = (row + 1) % 3;

	// ---------------- FILA 3 (INDICADOR TEMPERATURA BATERIA) ----------------
		uint8_t temp = DICCP->BpANLmaxt;
		char bar_buffer[11] = "          ";   // 10 espais + '\0'

		// Entre 40 i 50 °C s'omple; per sobre de 50 °C parpelleja (fase apagada = tot en blanc)
		if (temp >= 40 && !(temp > 50 && !blink_state))
		{
			uint8_t blocks = (temp >= 50) ? 10 : (temp - 40) + 1;
			for (uint8_t i = 0; i < blocks; i++) bar_buffer[i] = 0xFF;
		}

		lcd_send_cmd(0x80 | (0x54 + 5));      // fila 3 comença a 0x54; columna 5 la deixa centrada
		lcd_send_string(bar_buffer);

}



