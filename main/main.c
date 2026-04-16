#include <stdio.h>
#include "freertos/FreeRTOS.h"   // Núcleo de FreeRTOS
#include "freertos/task.h"       // Manejo de tareas
#include "freertos/queue.h"      // Manejo de colas (comunicación entre tareas/ISR)
#include "driver/gpio.h"         // Control de GPIO del ESP32

// ===================== DEFINICIÓN DE PINES =====================
#define LED_GPIO GPIO_NUM_4      // Pin donde está conectado el LED
#define BUTTON_GPIO GPIO_NUM_2   // Pin donde está conectado el botón

// ===================== COLAS =====================
// Cola para enviar eventos desde la ISR (interrupción)
static QueueHandle_t gpio_evt_queue = NULL;

// Cola para enviar estados desde la FSM hacia el LED
static QueueHandle_t led_queue = NULL;

// ===================== ENUM DE ESTADOS =====================
// Define los diferentes patrones de parpadeo del LED
typedef enum {
    LED_2_2,    // 2s encendido, 2s apagado
    LED_2_1,    // 2s encendido, 1s apagado
    LED_1_1,    // 1s encendido, 1s apagado
    LED_05_05,  // 0.5s encendido, 0.5s apagado
    LED_OFF,    // LED apagado
} led_enum_state;


// ===================== ISR (INTERRUPCIÓN) =====================
// Esta función se ejecuta automáticamente cuando ocurre el evento en el botón
// IMPORTANTE: Debe ser rápida y no bloquear
void IRAM_ATTR gpio_isr_handler(void* arg)
{
    int gpio_num = (int) arg; // Recupera el pin que generó la interrupción

    // Envía el evento a la cola desde ISR
    // Se usa versión "FromISR" porque estamos en contexto de interrupción
    xQueueSendFromISR(gpio_evt_queue, &gpio_num, NULL);
}


// ===================== CONFIGURACIÓN DE GPIO =====================
void config_GPIO(void)
{
    gpio_config_t io_conf = {0}; // Estructura de configuración

    // -------- CONFIGURAR LED COMO SALIDA --------
    io_conf.intr_type = GPIO_INTR_DISABLE;      // Sin interrupciones
    io_conf.mode = GPIO_MODE_OUTPUT;            // Modo salida
    io_conf.pin_bit_mask = (1ULL << LED_GPIO);  // Selección del pin
    gpio_config(&io_conf);

    // -------- CONFIGURAR BOTÓN COMO ENTRADA CON INTERRUPCIÓN --------
    io_conf.intr_type = GPIO_INTR_NEGEDGE;      // Interrupción por flanco de bajada
    io_conf.mode = GPIO_MODE_INPUT;             // Modo entrada
    io_conf.pin_bit_mask = (1ULL << BUTTON_GPIO);
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;    // Pull-up interno (botón a GND)
    gpio_config(&io_conf);

    // -------- INSTALAR SERVICIO DE INTERRUPCIONES --------
    gpio_install_isr_service(0);

    // -------- REGISTRAR ISR --------
    // Se asocia el pin con la función ISR
    gpio_isr_handler_add(BUTTON_GPIO, gpio_isr_handler, (void*) BUTTON_GPIO);
}


// ===================== TASK DEL BOTÓN (FSM) =====================
// Esta tarea implementa la máquina de estados del botón
// Ya no hace polling, ahora espera eventos de la ISR
void button_task(void *pvParameters)
{
    int io_num; // Variable para recibir el evento del GPIO

    // Estado inicial del LED
    led_enum_state led_state = LED_2_2;

    while (1) {

        // Espera bloqueante hasta que la ISR envíe un evento
        if (xQueueReceive(gpio_evt_queue, &io_num, portMAX_DELAY)) {

            // -------- DEBOUNCE --------
            // Pequeño retardo para evitar rebotes mecánicos del botón
            vTaskDelay(50 / portTICK_PERIOD_MS);

            // Verifica que el botón sigue presionado
            if (gpio_get_level(BUTTON_GPIO) == 0) {

                // -------- MÁQUINA DE ESTADOS --------
                // Cambia de estado cada vez que se presiona el botón
                switch (led_state) {
                    case LED_2_2:
                        led_state = LED_2_1;
                        break;
                    case LED_2_1:
                        led_state = LED_1_1;
                        break;
                    case LED_1_1:
                        led_state = LED_05_05;
                        break;
                    case LED_05_05:
                        led_state = LED_OFF;
                        break;
                    case LED_OFF:
                        led_state = LED_2_2;
                        break;
                }

                // -------- ENVIAR NUEVO ESTADO --------
                // Se envía el nuevo estado a la tarea del LED
                xQueueSend(led_queue, &led_state, portMAX_DELAY);
            }
        }
    }
}


// ===================== TASK DEL LED =====================
// Esta tarea ejecuta continuamente el comportamiento del LED
// basado en el estado actual (FSM temporal)
void led_task(void *pvParameters)
{
    led_enum_state led_state = LED_OFF; // Estado inicial

    int counter = 0; // Contador de tiempo (en ms aprox)

    while (1) {

        // -------- REVISAR SI HAY NUEVO ESTADO --------
        // No bloquea (timeout = 0), solo actualiza si hay algo nuevo
        led_enum_state new_state;
        if (xQueueReceive(led_queue, &new_state, 0)) {
            led_state = new_state; // Actualiza estado
            counter = 0;           // Reinicia temporización
        }

        // -------- FSM DEL LED --------
        // Controla el comportamiento dependiendo del estado
        switch (led_state) {

            case LED_2_2:
                if (counter == 0)
                    gpio_set_level(LED_GPIO, 1); // Encender LED

                if (counter == 2000)
                    gpio_set_level(LED_GPIO, 0); // Apagar LED

                if (counter >= 4000)
                    counter = 0; // Reiniciar ciclo
                break;

            case LED_2_1:
                if (counter == 0)
                    gpio_set_level(LED_GPIO, 1);

                if (counter == 2000)
                    gpio_set_level(LED_GPIO, 0);

                if (counter >= 3000)
                    counter = 0;
                break;

            case LED_1_1:
                if (counter == 0)
                    gpio_set_level(LED_GPIO, 1);

                if (counter == 1000)
                    gpio_set_level(LED_GPIO, 0);

                if (counter >= 2000)
                    counter = 0;
                break;

            case LED_05_05:
                if (counter == 0)
                    gpio_set_level(LED_GPIO, 1);

                if (counter == 500)
                    gpio_set_level(LED_GPIO, 0);

                if (counter >= 1000)
                    counter = 0;
                break;

            case LED_OFF:
                gpio_set_level(LED_GPIO, 0); // Siempre apagado
                break;
        }

        // -------- CONTROL DE TIEMPO --------
        // Pequeño delay para no saturar CPU
        vTaskDelay(10 / portTICK_PERIOD_MS);

        // Incrementa el contador (simula paso del tiempo)
        counter += 10;
    }
}


// ===================== FUNCIÓN PRINCIPAL =====================
void app_main(void)
{
    // Configura GPIO e interrupciones
    config_GPIO();

    // -------- CREACIÓN DE COLAS --------
    gpio_evt_queue = xQueueCreate(10, sizeof(int));                // Eventos del botón
    led_queue = xQueueCreate(1, sizeof(led_enum_state));           // Estado del LED

    // -------- CREACIÓN DE TAREAS --------
    xTaskCreate(button_task, "button_task", 2048, NULL, 10, NULL);
    xTaskCreate(led_task, "led_task", 2048, NULL, 5, NULL);
}