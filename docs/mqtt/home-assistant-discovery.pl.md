# Home Assistant Discovery

Ruch Home Assistant Discovery jest generowany oddzielnie od publicznego API MQTT.

## Przekaźnik

Typ kanału: `SUPLA_CHANNELTYPE_RELAY`

Funkcje kanału: `SUPLA_CHANNELFNC_CONTROLLINGTHEGATE`, `SUPLA_CHANNELFNC_POWERSWITCH`

### Publikowane topiki

#### Discovery przycisku przekaźnika impulsowego

- Topik: `homeassistant/button/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Przekaźniki impulsowe bram, bram garażowych, furtek i zamków drzwi.

Dodaje przycisk SBS lub Open obok encji osłony. Naciśnięcie wysyła OPEN_CLOSE bez flagi retain.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_1",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Open",
  "cmd_t": "~/execute_action",
  "pl_prs": "OPEN_CLOSE"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_1",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 SBS",
  "cmd_t": "~/execute_action",
  "pl_prs": "OPEN_CLOSE"
}
```

#### Konfiguracja discovery osłony

- Topik: `homeassistant/cover/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Funkcje osłon i przekaźników impulsowych.

Konfiguracja MQTT Discovery Home Assistanta dla kanału osłony lub przekaźnika impulsowego.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Door lock",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "payload_open": "true",
  "payload_close": null,
  "payload_stop": null,
  "dev_cla": "door"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Garage door",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "payload_open": "true",
  "payload_close": null,
  "payload_stop": null,
  "dev_cla": "garage"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Gate",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "payload_open": "true",
  "payload_close": null,
  "payload_stop": null,
  "dev_cla": "gate"
}
```

Przykład 4:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Gateway lock",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "payload_open": "true",
  "payload_close": null,
  "payload_stop": null,
  "dev_cla": "door"
}
```

#### Konfiguracja discovery światła

- Topik: `homeassistant/light/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Funkcje przekaźników światła.

Konfiguracja MQTT Discovery Home Assistanta dla kanału przekaźnika światła.

Przykład:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Light switch",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "pl_on": "true",
  "pl_off": "false"
}
```

#### Konfiguracja discovery przełącznika

- Topik: `homeassistant/switch/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Funkcje przekaźników przełączających.

Konfiguracja MQTT Discovery Home Assistanta dla kanału przekaźnika przełączającego.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Heater/cooling switch",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "pl_on": "true",
  "pl_off": "false"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Power switch",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "pl_on": "true",
  "pl_off": "false"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Pump switch",
  "stat_t": "~/state/on",
  "cmd_t": "~/set/on",
  "pl_on": "true",
  "pl_off": "false"
}
```

## Roleta

Typ kanału: `SUPLA_CHANNELTYPE_RELAY`

Funkcja kanału: `SUPLA_CHANNELFNC_CONTROLLINGTHEROLLERSHUTTER`

### Publikowane topiki

#### Konfiguracja discovery osłony

- Topik: `homeassistant/cover/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Funkcje osłon i przekaźników impulsowych.

Konfiguracja MQTT Discovery Home Assistanta dla kanału osłony lub przekaźnika impulsowego.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Curtain",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "dev_cla": "curtain"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Facade blind",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "tilt_cmd_t": "~/set/tilt",
  "tilt_status_t": "~/state/tilt",
  "tilt_min": 100,
  "tilt_max": 0,
  "tilt_opened_value": 0,
  "tilt_closed_value": 100,
  "tilt_status_tpl": "{% if int(value, default=0) <= 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}",
  "dev_cla": "shutter"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Projector screen",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "dev_cla": "shade"
}
```

Przykład 4:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Roller garage door",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "dev_cla": "garage"
}
```

Przykład 5:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Roller shutter",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "dev_cla": "shutter"
}
```

Przykład 6:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Roof window",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "dev_cla": "window"
}
```

Przykład 7:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Terrace awning",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "dev_cla": "awning"
}
```

Przykład 8:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Vertical blind",
  "cmd_t": "~/execute_action",
  "pl_open": "REVEAL",
  "pl_cls": "SHUT",
  "pl_stop": "STOP",
  "set_pos_t": "~/set/closing_percentage",
  "pos_t": "~/state/shut",
  "pos_open": 0,
  "pos_clsd": 100,
  "pos_tpl": "{% if value is defined %}{% if value | int < 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}{% else %}0{% endif %}",
  "tilt_cmd_t": "~/set/tilt",
  "tilt_status_t": "~/state/tilt",
  "tilt_min": 100,
  "tilt_max": 0,
  "tilt_opened_value": 0,
  "tilt_closed_value": 100,
  "tilt_status_tpl": "{% if int(value, default=0) <= 0 %}0{% elif value | int > 100 %}100{% else %}{{value | int}}{% endif %}",
  "dev_cla": "shutter"
}
```

## Ściemniacz

Typ kanału: `SUPLA_CHANNELTYPE_DIMMER`

Funkcja kanału: `SUPLA_CHANNELFNC_DIMMER`

### Publikowane topiki

#### Konfiguracja discovery światła

- Topik: `homeassistant/light/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Funkcja DIMMER na kanale ściemniacza typu legacy.

Konfiguracja MQTT Discovery Home Assistanta dla ściemniacza.

Przykład:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/4/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/4",
  "uniq_id": "supla_000000000000_4_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "Dimmer",
  "stat_t": "~/state/on",
  "cmd_t": "~/execute_action",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/brightness"
}
```

## Sterownik RGB

Typ kanału: `SUPLA_CHANNELTYPE_RGBLEDCONTROLLER`

Funkcja kanału: `SUPLA_CHANNELFNC_RGBLIGHTING`

### Publikowane topiki

#### Konfiguracja discovery światła

- Topik: `homeassistant/light/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Funkcja RGBLIGHTING na kanale RGB typu legacy.

Konfiguracja MQTT Discovery Home Assistanta dla światła RGB.

Przykład:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/5/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/5",
  "uniq_id": "supla_000000000000_5_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "RGB Lighting",
  "stat_t": "~/state/on",
  "cmd_t": "~/execute_action",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/color_brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/color_brightness",
  "rgb_stat_t": "~/state/color",
  "rgb_cmd_t": "~/set/color"
}
```

## Sterownik ściemniacza i RGB

Typ kanału: `SUPLA_CHANNELTYPE_DIMMERANDRGBLED`

Funkcje kanału: `SUPLA_CHANNELFNC_DIMMER`, `SUPLA_CHANNELFNC_DIMMERANDRGBLIGHTING`, `SUPLA_CHANNELFNC_DIMMER_CCT`, `SUPLA_CHANNELFNC_DIMMER_CCT_AND_RGB`, `SUPLA_CHANNELFNC_RGBLIGHTING`

### Publikowane topiki

#### Konfiguracja discovery światła

- Topik: `homeassistant/light/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Aktywne funkcje na konfigurowalnych kanałach oświetlenia.

Aktywna funkcja kanału określa, czy discovery udostępnia encję Dimmer, CCT czy RGB. Funkcje łączone udostępniają dwie niezależne encje. Dla funkcji NONE lista encji jest pusta. Część biała zachowuje sub-ID 0, a RGB sub-ID 1.

Discovery CCT przelicza skalę SUPLA na kelwiny. Definicje kompilacji SDK `SUPLA_MQTT_CCT_MIN_KELVIN` i `SUPLA_MQTT_CCT_MAX_KELVIN` pozwalają zmienić domyślny zakres 2700–6500 K.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "CCT",
  "stat_t": "~/state/dimmer/on",
  "cmd_t": "~/execute_action/dimmer",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/brightness",
  "color_temp_kelvin": true,
  "min_kelvin": 2700,
  "max_kelvin": 6500,
  "color_temp_state_topic": "~/state/white_temperature",
  "color_temp_command_topic": "~/set/white_temperature",
  "color_temp_value_template": "{{ (2700 + (value | int) * 3800 / 100) | round(0) | int if value != '' else '' }}",
  "color_temp_command_template": "{{ [0, [100, (((value | int) - 2700) * 100 / 3800) | round(0) | int] | min] | max }}"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "Dimmer",
  "stat_t": "~/state/dimmer/on",
  "cmd_t": "~/execute_action/dimmer",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/brightness"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/6/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/6",
  "uniq_id": "supla_000000000000_6_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "Dimmer",
  "stat_t": "~/state/dimmer/on",
  "cmd_t": "~/execute_action/dimmer",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/brightness"
}
```

Przykład 4:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_1",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "RGB Lighting",
  "stat_t": "~/state/rgb/on",
  "cmd_t": "~/execute_action/rgb",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/color_brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/color_brightness",
  "rgb_stat_t": "~/state/color",
  "rgb_cmd_t": "~/set/color"
}
```

Przykład 5:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/6/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/6",
  "uniq_id": "supla_000000000000_6_1",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "RGB Lighting",
  "stat_t": "~/state/rgb/on",
  "cmd_t": "~/execute_action/rgb",
  "pl_on": "TURN_ON",
  "pl_off": "TURN_OFF",
  "stat_val_tpl": "{% if value == \"true\" %}TURN_ON{% else %}TURN_OFF{% endif %}",
  "on_cmd_type": "last",
  "bri_cmd_t": "~/set/color_brightness",
  "bri_scl": 100,
  "bri_stat_t": "~/state/color_brightness",
  "rgb_stat_t": "~/state/color",
  "rgb_cmd_t": "~/set/color"
}
```

## Termometr

Typ kanału: `SUPLA_CHANNELTYPE_THERMOMETER`

Funkcja kanału: `0`

### Publikowane topiki

#### Konfiguracja discovery czujnika

- Topik: `homeassistant/sensor/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Kanały czujników temperatury, wilgotności i liczników energii.

Konfiguracja MQTT Discovery Home Assistanta dla czujnika temperatury, wilgotności lub licznika energii.

Przykład:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/2/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/2",
  "uniq_id": "supla_000000000000_2_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#2 Temperature",
  "dev_cla": "temperature",
  "stat_cla": "measurement",
  "unit_of_meas": "°C",
  "stat_t": "~/state/temperature"
}
```

## Czujnik wilgotności i temperatury

Typ kanału: `SUPLA_CHANNELTYPE_HUMIDITYANDTEMPSENSOR`

Funkcja kanału: `0`

### Publikowane topiki

#### Konfiguracja discovery czujnika

- Topik: `homeassistant/sensor/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Kanały czujników temperatury, wilgotności i liczników energii.

Konfiguracja MQTT Discovery Home Assistanta dla czujnika temperatury, wilgotności lub licznika energii.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/3/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/3",
  "uniq_id": "supla_000000000000_3_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#3 Humidity",
  "dev_cla": "humidity",
  "stat_cla": "measurement",
  "unit_of_meas": "%",
  "stat_t": "~/state/humidity"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/3/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/3",
  "uniq_id": "supla_000000000000_3_1",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#3 Temperature",
  "dev_cla": "temperature",
  "stat_cla": "measurement",
  "unit_of_meas": "°C",
  "stat_t": "~/state/temperature"
}
```

## HVAC

Typ kanału: `SUPLA_CHANNELTYPE_HVAC`

Funkcje kanału: `SUPLA_CHANNELFNC_HVAC_THERMOSTAT`, `SUPLA_CHANNELFNC_HVAC_THERMOSTAT_HEAT_COOL`

### Publikowane topiki

#### Konfiguracja discovery HVAC

- Topik: `homeassistant/climate/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Kanały termostatów HVAC.

Konfiguracja MQTT Discovery Home Assistanta dla kanału HVAC.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Thermostat",
  "action_topic": "~/state/action",
  "current_temperature_topic": "prefix/supla/devices/my-device-0405ab/channels/-1/state/temperature",
  "current_humidity_topic": "None",
  "max_temp": "-327.68",
  "min_temp": "-327.68",
  "modes": [
    "off",
    "auto",
    "cool"
  ],
  "mode_stat_t": "~/state/mode",
  "mode_command_topic": "~/execute_action",
  "power_command_topic": "~/execute_action",
  "payload_off": "turn_off",
  "payload_on": "turn_on",
  "temperature_unit": "C",
  "temp_step": "0.1",
  "temperature_command_topic": "~/set/temperature_setpoint",
  "temperature_state_topic": "~/state/temperature_setpoint"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Thermostat",
  "action_topic": "~/state/action",
  "current_temperature_topic": "prefix/supla/devices/my-device-0405ab/channels/-1/state/temperature",
  "current_humidity_topic": "None",
  "max_temp": "-327.68",
  "min_temp": "-327.68",
  "modes": [
    "off",
    "auto",
    "heat",
    "cool",
    "heat_cool"
  ],
  "mode_stat_t": "~/state/mode",
  "mode_command_topic": "~/execute_action",
  "power_command_topic": "~/execute_action",
  "payload_off": "turn_off",
  "payload_on": "turn_on",
  "temperature_unit": "C",
  "temp_step": "0.1",
  "temperature_high_command_topic": "~/set/temperature_setpoint_cool",
  "temperature_high_state_topic": "~/state/temperature_setpoint_cool",
  "temperature_low_command_topic": "~/set/temperature_setpoint_heat",
  "temperature_low_state_topic": "~/state/temperature_setpoint_heat"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Thermostat",
  "action_topic": "~/state/action",
  "current_temperature_topic": "prefix/supla/devices/my-device-0405ab/channels/-1/state/temperature",
  "current_humidity_topic": "None",
  "max_temp": "-327.68",
  "min_temp": "-327.68",
  "modes": [
    "off",
    "auto",
    "heat"
  ],
  "mode_stat_t": "~/state/mode",
  "mode_command_topic": "~/execute_action",
  "power_command_topic": "~/execute_action",
  "payload_off": "turn_off",
  "payload_on": "turn_on",
  "temperature_unit": "C",
  "temp_step": "0.1",
  "temperature_command_topic": "~/set/temperature_setpoint",
  "temperature_state_topic": "~/state/temperature_setpoint"
}
```

## Licznik energii elektrycznej

Typ kanału: `SUPLA_CHANNELTYPE_ELECTRICITY_METER`

Funkcja kanału: `SUPLA_CHANNELFNC_ELECTRICITY_METER`

### Publikowane topiki

#### Konfiguracja discovery czujnika

- Topik: `homeassistant/sensor/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Kanały czujników temperatury, wilgotności i liczników energii.

Konfiguracja MQTT Discovery Home Assistanta dla czujnika temperatury, wilgotności lub licznika energii.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_1",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward active energy)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/total_forward_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_2",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse active energy)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/total_reverse_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_3",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward balanced active energy)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/total_forward_balanced_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 4:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_4",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse balanced active energy)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/total_reverse_balanced_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 5:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_5",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward active energy - Phase 1)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/phases/1/total_forward_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 6:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_6",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse active energy - Phase 1)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/phases/1/total_reverse_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 7:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_7",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward reactive energy - Phase 1)",
  "unit_of_meas": "kvarh",
  "stat_t": "~/state/phases/1/total_forward_reactive_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "reactive_energy"
}
```

Przykład 8:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_8",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse reactive energy - Phase 1)",
  "unit_of_meas": "kvarh",
  "stat_t": "~/state/phases/1/total_reverse_reactive_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "reactive_energy"
}
```

Przykład 9:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_9",
  "qos": 0,
  "name": "#0 Electricity Meter (Frequency - Phase 1)",
  "unit_of_meas": "Hz",
  "stat_t": "~/state/phases/1/frequency",
  "stat_cla": "measurement",
  "dev_cla": "frequency"
}
```

Przykład 10:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_10",
  "qos": 0,
  "name": "#0 Electricity Meter (Voltage - Phase 1)",
  "unit_of_meas": "V",
  "stat_t": "~/state/phases/1/voltage",
  "stat_cla": "measurement",
  "dev_cla": "voltage"
}
```

Przykład 11:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_11",
  "qos": 0,
  "name": "#0 Electricity Meter (Current - Phase 1)",
  "unit_of_meas": "A",
  "stat_t": "~/state/phases/1/current",
  "stat_cla": "measurement",
  "dev_cla": "current"
}
```

Przykład 12:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_12",
  "qos": 0,
  "name": "#0 Electricity Meter (Power active - Phase 1)",
  "unit_of_meas": "W",
  "stat_t": "~/state/phases/1/power_active",
  "stat_cla": "measurement",
  "dev_cla": "power"
}
```

Przykład 13:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_13",
  "qos": 0,
  "name": "#0 Electricity Meter (Power reactive - Phase 1)",
  "unit_of_meas": "var",
  "stat_t": "~/state/phases/1/power_reactive",
  "stat_cla": "measurement",
  "dev_cla": "reactive_power"
}
```

Przykład 14:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_14",
  "qos": 0,
  "name": "#0 Electricity Meter (Power apparent - Phase 1)",
  "unit_of_meas": "VA",
  "stat_t": "~/state/phases/1/power_apparent",
  "stat_cla": "measurement",
  "dev_cla": "apparent_power"
}
```

Przykład 15:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_15",
  "qos": 0,
  "name": "#0 Electricity Meter (Power factor - Phase 1)",
  "unit_of_meas": "",
  "stat_t": "~/state/phases/1/power_factor",
  "stat_cla": "measurement",
  "dev_cla": "power_factor"
}
```

Przykład 16:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_16",
  "qos": 0,
  "name": "#0 Electricity Meter (Phase angle - Phase 1)",
  "unit_of_meas": "°",
  "stat_t": "~/state/phases/1/phase_angle",
  "stat_cla": "measurement"
}
```

Przykład 17:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_17",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward active energy - Phase 2)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/phases/2/total_forward_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 18:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_18",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse active energy - Phase 2)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/phases/2/total_reverse_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 19:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_19",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward reactive energy - Phase 2)",
  "unit_of_meas": "kvarh",
  "stat_t": "~/state/phases/2/total_forward_reactive_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "reactive_energy"
}
```

Przykład 20:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_20",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse reactive energy - Phase 2)",
  "unit_of_meas": "kvarh",
  "stat_t": "~/state/phases/2/total_reverse_reactive_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "reactive_energy"
}
```

Przykład 21:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_21",
  "qos": 0,
  "name": "#0 Electricity Meter (Frequency - Phase 2)",
  "unit_of_meas": "Hz",
  "stat_t": "~/state/phases/2/frequency",
  "stat_cla": "measurement",
  "dev_cla": "frequency"
}
```

Przykład 22:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_22",
  "qos": 0,
  "name": "#0 Electricity Meter (Voltage - Phase 2)",
  "unit_of_meas": "V",
  "stat_t": "~/state/phases/2/voltage",
  "stat_cla": "measurement",
  "dev_cla": "voltage"
}
```

Przykład 23:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_23",
  "qos": 0,
  "name": "#0 Electricity Meter (Current - Phase 2)",
  "unit_of_meas": "A",
  "stat_t": "~/state/phases/2/current",
  "stat_cla": "measurement",
  "dev_cla": "current"
}
```

Przykład 24:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_24",
  "qos": 0,
  "name": "#0 Electricity Meter (Power active - Phase 2)",
  "unit_of_meas": "W",
  "stat_t": "~/state/phases/2/power_active",
  "stat_cla": "measurement",
  "dev_cla": "power"
}
```

Przykład 25:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_25",
  "qos": 0,
  "name": "#0 Electricity Meter (Power reactive - Phase 2)",
  "unit_of_meas": "var",
  "stat_t": "~/state/phases/2/power_reactive",
  "stat_cla": "measurement",
  "dev_cla": "reactive_power"
}
```

Przykład 26:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_26",
  "qos": 0,
  "name": "#0 Electricity Meter (Power apparent - Phase 2)",
  "unit_of_meas": "VA",
  "stat_t": "~/state/phases/2/power_apparent",
  "stat_cla": "measurement",
  "dev_cla": "apparent_power"
}
```

Przykład 27:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_27",
  "qos": 0,
  "name": "#0 Electricity Meter (Power factor - Phase 2)",
  "unit_of_meas": "",
  "stat_t": "~/state/phases/2/power_factor",
  "stat_cla": "measurement",
  "dev_cla": "power_factor"
}
```

Przykład 28:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_28",
  "qos": 0,
  "name": "#0 Electricity Meter (Phase angle - Phase 2)",
  "unit_of_meas": "°",
  "stat_t": "~/state/phases/2/phase_angle",
  "stat_cla": "measurement"
}
```

Przykład 29:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_29",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward active energy - Phase 3)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/phases/3/total_forward_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 30:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_30",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse active energy - Phase 3)",
  "unit_of_meas": "kWh",
  "stat_t": "~/state/phases/3/total_reverse_active_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "energy"
}
```

Przykład 31:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_31",
  "qos": 0,
  "name": "#0 Electricity Meter (Total forward reactive energy - Phase 3)",
  "unit_of_meas": "kvarh",
  "stat_t": "~/state/phases/3/total_forward_reactive_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "reactive_energy"
}
```

Przykład 32:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_32",
  "qos": 0,
  "name": "#0 Electricity Meter (Total reverse reactive energy - Phase 3)",
  "unit_of_meas": "kvarh",
  "stat_t": "~/state/phases/3/total_reverse_reactive_energy",
  "stat_cla": "total_increasing",
  "dev_cla": "reactive_energy"
}
```

Przykład 33:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_33",
  "qos": 0,
  "name": "#0 Electricity Meter (Frequency - Phase 3)",
  "unit_of_meas": "Hz",
  "stat_t": "~/state/phases/3/frequency",
  "stat_cla": "measurement",
  "dev_cla": "frequency"
}
```

Przykład 34:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_34",
  "qos": 0,
  "name": "#0 Electricity Meter (Voltage - Phase 3)",
  "unit_of_meas": "V",
  "stat_t": "~/state/phases/3/voltage",
  "stat_cla": "measurement",
  "dev_cla": "voltage"
}
```

Przykład 35:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_35",
  "qos": 0,
  "name": "#0 Electricity Meter (Current - Phase 3)",
  "unit_of_meas": "A",
  "stat_t": "~/state/phases/3/current",
  "stat_cla": "measurement",
  "dev_cla": "current"
}
```

Przykład 36:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_36",
  "qos": 0,
  "name": "#0 Electricity Meter (Power active - Phase 3)",
  "unit_of_meas": "W",
  "stat_t": "~/state/phases/3/power_active",
  "stat_cla": "measurement",
  "dev_cla": "power"
}
```

Przykład 37:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_37",
  "qos": 0,
  "name": "#0 Electricity Meter (Power reactive - Phase 3)",
  "unit_of_meas": "var",
  "stat_t": "~/state/phases/3/power_reactive",
  "stat_cla": "measurement",
  "dev_cla": "reactive_power"
}
```

Przykład 38:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_38",
  "qos": 0,
  "name": "#0 Electricity Meter (Power apparent - Phase 3)",
  "unit_of_meas": "VA",
  "stat_t": "~/state/phases/3/power_apparent",
  "stat_cla": "measurement",
  "dev_cla": "apparent_power"
}
```

Przykład 39:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_39",
  "qos": 0,
  "name": "#0 Electricity Meter (Power factor - Phase 3)",
  "unit_of_meas": "",
  "stat_t": "~/state/phases/3/power_factor",
  "stat_cla": "measurement",
  "dev_cla": "power_factor"
}
```

Przykład 40:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_40",
  "qos": 0,
  "name": "#0 Electricity Meter (Phase angle - Phase 3)",
  "unit_of_meas": "°",
  "stat_t": "~/state/phases/3/phase_angle",
  "stat_cla": "measurement"
}
```

## Czujnik binarny

Typ kanału: `SUPLA_CHANNELTYPE_BINARYSENSOR`

Funkcja kanału: `SUPLA_CHANNELFNC_OPENINGSENSOR_DOOR`

### Publikowane topiki

#### Konfiguracja discovery czujnika binarnego

- Topik: `homeassistant/binary_sensor/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Kanały czujników binarnych ze skonfigurowaną funkcją.

Konfiguracja MQTT Discovery Home Assistanta dla kanału czujnika binarnego.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Alarm armament sensor",
  "stat_t": "~/state"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Binary sensor",
  "stat_t": "~/state"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Container level sensor",
  "stat_t": "~/state"
}
```

Przykład 4:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Door sensor",
  "stat_t": "~/state",
  "dev_cla": "door",
  "payload_on": "open",
  "payload_off": "closed"
}
```

Przykład 5:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Flood sensor",
  "stat_t": "~/state",
  "dev_cla": "moisture"
}
```

Przykład 6:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Garage door sensor",
  "stat_t": "~/state",
  "dev_cla": "garage_door",
  "payload_on": "open",
  "payload_off": "closed"
}
```

Przykład 7:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Gate sensor",
  "stat_t": "~/state",
  "dev_cla": "garage_door",
  "payload_on": "open",
  "payload_off": "closed"
}
```

Przykład 8:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Gateway sensor",
  "stat_t": "~/state",
  "dev_cla": "door",
  "payload_on": "open",
  "payload_off": "closed"
}
```

Przykład 9:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Hotel card sensor",
  "stat_t": "~/state"
}
```

Przykład 10:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Liquid sensor",
  "stat_t": "~/state",
  "dev_cla": "moisture"
}
```

Przykład 11:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Mail sensor",
  "stat_t": "~/state"
}
```

Przykład 12:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Motion sensor",
  "stat_t": "~/state"
}
```

Przykład 13:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Roller shutter sensor",
  "stat_t": "~/state",
  "dev_cla": "window",
  "payload_on": "open",
  "payload_off": "closed"
}
```

Przykład 14:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Roof window sensor",
  "stat_t": "~/state",
  "dev_cla": "window",
  "payload_on": "open",
  "payload_off": "closed"
}
```

Przykład 15:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "avty": [
    {
      "t": "prefix/supla/devices/my-device-0405ab/state/connected",
      "pl_avail": "true",
      "pl_not_avail": "false"
    },
    {
      "t": "prefix/supla/devices/my-device-0405ab/channels/0/state/available",
      "pl_avail": "true",
      "pl_not_avail": "false"
    }
  ],
  "avty_mode": "all",
  "~": "prefix/supla/devices/my-device-0405ab/channels/0",
  "uniq_id": "supla_000000000000_0_0",
  "qos": 0,
  "ret": false,
  "opt": false,
  "name": "#0 Window sensor",
  "stat_t": "~/state",
  "dev_cla": "window",
  "payload_on": "open",
  "payload_off": "closed"
}
```

## Kanał

Typ kanału: `SUPLA_CHANNELTYPE_ACTIONTRIGGER`

Funkcja kanału: `SUPLA_CHANNELFNC_ACTIONTRIGGER`

### Publikowane topiki

#### Konfiguracja discovery wyzwalacza akcji

- Topik: `homeassistant/device_automation/supla/000000000000_{channel}_{sub_id}/config`
- Typ payloadu: `json`
- QoS: `0`
- Retain: `true`
- Dostępność: Kanały wyzwalaczy akcji.

Konfiguracja MQTT Discovery Home Assistanta dla możliwości wyzwalacza akcji.

Przykład 1:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_long_press",
  "type": "button_long_press",
  "subtype": "button_1",
  "payload": "button_long_press"
}
```

Przykład 2:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_short_press",
  "type": "button_short_press",
  "subtype": "button_1",
  "payload": "button_short_press"
}
```

Przykład 3:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_double_press",
  "type": "button_double_press",
  "subtype": "button_1",
  "payload": "button_double_press"
}
```

Przykład 4:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_triple_press",
  "type": "button_triple_press",
  "subtype": "button_1",
  "payload": "button_triple_press"
}
```

Przykład 5:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_quadruple_press",
  "type": "button_quadruple_press",
  "subtype": "button_1",
  "payload": "button_quadruple_press"
}
```

Przykład 6:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_quintuple_press",
  "type": "button_quintuple_press",
  "subtype": "button_1",
  "payload": "button_quintuple_press"
}
```

Przykład 7:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_turn_on",
  "type": "button_turn_on",
  "subtype": "button_1",
  "payload": "button_turn_on"
}
```

Przykład 8:

```json
{
  "dev": {
    "ids": "my-device-0405ab",
    "mf": "Unknown",
    "name": "My Device",
    "sw": ""
  },
  "qos": 0,
  "ret": false,
  "automation_type": "trigger",
  "topic": "prefix/supla/devices/my-device-0405ab/channels/0/button_turn_off",
  "type": "button_turn_off",
  "subtype": "button_1",
  "payload": "button_turn_off"
}
```
