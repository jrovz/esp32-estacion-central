/*
 * Núcleo de la estación central: broker MQTT, autenticación, entrada de datos verificados,
 * órdenes y alta de dispositivos (docs/protocolo.md).
 *
 * Tareas:
 *  - "broker": Mosquitto embebido (broker.c). Sus callbacks solo copian y deciden rápido.
 *  - "central": procesa la bandeja de entrada (mensajes del broker, última voluntad,
 *    peticiones de la UI), publica con el cliente MQTT interno y lleva las caducidades.
 * La UI nunca publica: deja peticiones con las funciones central_* (no bloquean).
 */
#pragma once

#include <stdbool.h>

#include "central_proto.h"

/* Arranca broker, cliente interno y tarea central. Llamar tras net_start(). */
void central_start(void);

bool central_cmd(const char *id, cp_op_t op, int arg);
bool central_adopt_approve(const char *id, const char *name, const char *room);
bool central_adopt_reject(const char *id);
/* Da de baja: ordena "unadopt" si está en línea y lo borra del registro y de NVS. */
bool central_forget(const char *id);

/* ---- para broker.c ---- */

/* Secreto aleatorio de esta sesión para el usuario "central" (32 hex). */
const char *central_secret(void);
/* Copia un mensaje publicado por `sender` a la bandeja. Nunca bloquea. */
void central_ingest(const char *sender, const char *topic, const char *data, int len);
