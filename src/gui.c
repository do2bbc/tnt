/* Structured frontend protocol for native TNT clients. */

#include "tnt.h"
#include "gui.h"

#include <ctype.h>

#define GUI_MAX_MESSAGE 4096

extern int tnc_channels;
extern int act_channel;
extern int act_mode;
extern struct channel_stat *ch_stat;
extern int queue_cmd_data(int channel, char code, int len, int flag,
                          char *data);
extern void cmd_xconnect_ext(int par1, int par2, int par3, int channel,
                             int len, int mode, char *str);
extern void sel_connect(int channel);
extern void sel_command(void);
extern void sel_monitor(void);
extern void cmd_input(int channel, int mode, char *str, int len, int flag);
extern void keyboard_server(int *state, char *ch);
extern void gui_switch_backend(void);
extern int act_state;
extern int backend_enabled(void);
extern const char *backend_channel_name(int channel);
extern char backend_names[2][16];
extern int backend_current(void);
extern int input_linelen;
extern void write_frontend_packet(char *buffer, int length);
extern void gui_replay_history(void);
extern int LINES;
extern int COLS;
extern int scr_divide;
extern int lines_moncon;
extern int input_linelen;

static char input_buffer[GUI_MAX_MESSAGE];
static int input_length;
static int last_connection_state[256];
static int last_unread[256];
static char last_call[256][257];

static int
json_append(char *buffer, size_t capacity, size_t *length, const char *text)
{
  size_t text_length = strlen(text);

  if (*length + text_length >= capacity)
    return 0;
  memcpy(buffer + *length, text, text_length + 1);
  *length += text_length;
  return 1;
}

static int
json_append_string(char *buffer, size_t capacity, size_t *length,
                   const char *text, int text_length)
{
  int i;

  if (!json_append(buffer, capacity, length, "\""))
    return 0;
  if (text_length < 0)
    text_length = strlen(text);
  for (i = 0; i < text_length; i++) {
    unsigned char ch = (unsigned char)text[i];
    char escaped[7];
    const char *value = NULL;

    switch (ch) {
    case '"':
      value = "\\\"";
      break;
    case '\\':
      value = "\\\\";
      break;
    case '\b':
      value = "\\b";
      break;
    case '\f':
      value = "\\f";
      break;
    case '\n':
      value = "\\n";
      break;
    case '\r':
      value = "\\r";
      break;
    case '\t':
      value = "\\t";
      break;
    default:
      if (ch < 0x20) {
        snprintf(escaped, sizeof(escaped), "\\u%04x", ch);
        value = escaped;
      }
      else if (ch >= 0x80) {
        snprintf(escaped, sizeof(escaped), "\\u%04x", ch);
        value = escaped;
      }
      break;
    }
    if (value != NULL) {
      if (!json_append(buffer, capacity, length, value))
        return 0;
    }
    else {
      if (*length + 1 >= capacity)
        return 0;
      buffer[(*length)++] = (char)ch;
      buffer[*length] = '\0';
    }
  }
  return json_append(buffer, capacity, length, "\"");
}

static int
json_append_number(char *buffer, size_t capacity, size_t *length, long value)
{
  char number[32];

  snprintf(number, sizeof(number), "%ld", value);
  return json_append(buffer, capacity, length, number);
}

static void
gui_send(const char *buffer)
{
  char newline[GUI_MAX_MESSAGE + 1];
  size_t length = strlen(buffer);

  if (length >= sizeof(newline))
    return;
  memcpy(newline, buffer, length);
  newline[length++] = '\n';
  newline[length] = '\0';
  write_frontend_packet(newline, length);
}

static void
gui_error(long id, const char *message)
{
  char response[1024];
  size_t length = 0;

  if (!json_append(response, sizeof(response), &length,
                   "{\"type\":\"error\",\"id\":"))
    return;
  if (!json_append_number(response, sizeof(response), &length, id) ||
      !json_append(response, sizeof(response), &length, ",\"message\":") ||
      !json_append_string(response, sizeof(response), &length, message, -1) ||
      !json_append(response, sizeof(response), &length, "}"))
    return;
  gui_send(response);
}

static const char *
json_skip_space(const char *text)
{
  while (*text != '\0' && isspace((unsigned char)*text))
    text++;
  return text;
}

static const char *
json_member_value(const char *json, const char *name)
{
  size_t name_length = strlen(name);
  const char *position = json_skip_space(json);

  if (*position++ != '{')
    return NULL;
  while (*position != '\0') {
    position = json_skip_space(position);
    if (*position == '}')
      return NULL;
    if (*position != '"' || strncmp(position + 1, name, name_length) != 0 ||
        position[name_length + 1] != '"')
      ;
    else {
      position += name_length + 2;
      position = json_skip_space(position);
      if (*position == ':')
        return json_skip_space(position + 1);
    }

    while (*position != '\0') {
      if (*position == '"' ) {
        position++;
        while (*position != '\0' && *position != '"') {
          if (*position == '\\' && position[1] != '\0')
            position++;
          position++;
        }
      }
      else if (*position == ',' || *position == '}') {
        break;
      }
      position++;
    }
    if (*position == '}')
      return NULL;
    if (*position == ',')
      position++;
  }
  return NULL;
}

static int
json_get_integer(const char *json, const char *name, long *result)
{
  const char *value = json_member_value(json, name);
  char *end;

  if (value == NULL || *value == '"')
    return 0;
  *result = strtol(value, &end, 10);
  return end != value;
}

static int
json_hex_value(char ch)
{
  if (ch >= '0' && ch <= '9')
    return ch - '0';
  if (ch >= 'a' && ch <= 'f')
    return ch - 'a' + 10;
  if (ch >= 'A' && ch <= 'F')
    return ch - 'A' + 10;
  return -1;
}

static int
json_get_string(const char *json, const char *name, char *result,
                size_t capacity)
{
  const char *value = json_member_value(json, name);
  size_t length = 0;

  if (value == NULL || *value++ != '"')
    return 0;
  while (*value != '\0' && *value != '"') {
    unsigned char ch = (unsigned char)*value++;

    if (ch == '\\') {
      ch = (unsigned char)*value++;
      switch (ch) {
      case 'b':
        ch = '\b';
        break;
      case 'f':
        ch = '\f';
        break;
      case 'n':
        ch = '\n';
        break;
      case 'r':
        ch = '\r';
        break;
      case 't':
        ch = '\t';
        break;
      case 'u': {
        int code = 0;
        int i;

        for (i = 0; i < 4; i++) {
          int digit = json_hex_value(value[i]);

          if (digit < 0)
            return 0;
          code = code * 16 + digit;
        }
        value += 4;
        if (code > 0xff)
          return 0;
        ch = (unsigned char)code;
        break;
      }
      case '"':
      case '\\':
      case '/':
        break;
      default:
        return 0;
      }
    }
    if (length + 1 >= capacity)
      return 0;
    result[length++] = (char)ch;
  }
  if (*value != '"')
    return 0;
  result[length] = '\0';
  return 1;
}

static const char *
connection_name(int state)
{
  switch (state) {
  case CS_SETUP:
    return "connecting";
  case CS_CONN:
    return "connected";
  default:
    return "disconnected";
  }
}

static void
gui_channel_response(char *response, size_t capacity, size_t *length,
                     int channel)
{
  struct channel_stat *channel_data = &ch_stat[channel];

  json_append(response, capacity, length, "{\"id\":");
  json_append_number(response, capacity, length, channel);
  json_append(response, capacity, length, ",\"state\":");
  json_append_string(response, capacity, length,
                     connection_name(channel_data->conn_state), -1);
  json_append(response, capacity, length, ",\"call\":");
  json_append_string(response, capacity, length, channel_data->call, -1);
  json_append(response, capacity, length, ",\"mycall\":");
  json_append_string(response, capacity, length, channel_data->mycall, -1);
  json_append(response, capacity, length, ",\"received_frames\":");
  json_append_number(response, capacity, length, channel_data->rcv_frms);
  json_append(response, capacity, length, ",\"sent_frames\":");
  json_append_number(response, capacity, length, channel_data->snd_frms);
  json_append(response, capacity, length, ",\"unread\":");
  json_append(response, capacity, length,
              channel_data->not_disp ? "true" : "false");
  json_append(response, capacity, length, "}");
}

static void
gui_snapshot(long id)
{
  char response[GUI_MAX_MESSAGE];
  size_t length = 0;
  int channel;

  json_append(response, sizeof(response), &length,
              "{\"type\":\"snapshot\",\"id\":");
  json_append_number(response, sizeof(response), &length, id);
  json_append(response, sizeof(response), &length, ",\"protocol\":1,\"channels\":[");
  for (channel = 0; channel < tnc_channels; channel++) {
    if (channel > 0)
      json_append(response, sizeof(response), &length, ",");
    gui_channel_response(response, sizeof(response), &length, channel);
  }
  json_append(response, sizeof(response), &length, "],\"active_channel\":");
  json_append_number(response, sizeof(response), &length, act_channel);
  json_append(response, sizeof(response), &length, ",\"mode\":");
  json_append_string(response, sizeof(response), &length,
                     act_mode == M_MONITOR ? "monitor" :
                     act_mode == M_COMMAND ? "command" : "connect", -1);
  json_append(response, sizeof(response), &length, ",\"backend\":");
  json_append_string(response, sizeof(response), &length,
                     backend_enabled() ? backend_channel_name(act_channel) : "", -1);
  json_append(response, sizeof(response), &length, ",\"input_length\":");
  json_append_number(response, sizeof(response), &length, input_linelen);
  json_append(response, sizeof(response), &length, "}");
  gui_send(response);
}

void
gui_status_line(const char *kind, int channel, const char *line,
                int length, unsigned char attribute)
{
  char event[GUI_MAX_MESSAGE];
  size_t output_length = 0;

  json_append(event, sizeof(event), &output_length,
              "{\"type\":\"status\",\"kind\":");
  json_append_string(event, sizeof(event), &output_length, kind, -1);
  json_append(event, sizeof(event), &output_length, ",\"channel\":");
  json_append_number(event, sizeof(event), &output_length, channel);
  json_append(event, sizeof(event), &output_length, ",\"attribute\":");
  json_append_number(event, sizeof(event), &output_length, attribute);
  json_append(event, sizeof(event), &output_length, ",\"data\":");
  json_append_string(event, sizeof(event), &output_length, line, length);
  json_append(event, sizeof(event), &output_length, "}");
  gui_send(event);
}

void
gui_status_update(void)
{
  gui_replay_history();
}

void
gui_layout_update(void)
{
  char event[1024];
  size_t output_length = 0;
  int monitor_lines = lines_moncon;
  int divide = scr_divide;
  int input_lines;
  int output_lines;

  if (monitor_lines > LINES - 10)
    monitor_lines = LINES - 10;
  if (divide < 2 || divide > 40 ||
      (LINES - monitor_lines) / divide < 3)
    divide = 3;
  input_lines = (LINES - monitor_lines) / divide - 1;
  output_lines =
      (LINES - monitor_lines) - (LINES - monitor_lines) / divide - 1;

  json_append(event, sizeof(event), &output_length,
              "{\"type\":\"layout\",\"rows\":");
  json_append_number(event, sizeof(event), &output_length, LINES);
  json_append(event, sizeof(event), &output_length, ",\"cols\":");
  json_append_number(event, sizeof(event), &output_length, COLS);
  json_append(event, sizeof(event), &output_length, ",\"input_lines\":");
  json_append_number(event, sizeof(event), &output_length, input_lines);
  json_append(event, sizeof(event), &output_length, ",\"output_lines\":");
  json_append_number(event, sizeof(event), &output_length, output_lines);
  json_append(event, sizeof(event), &output_length, ",\"status_lines\":1,\"monitor_lines\":");
  json_append_number(event, sizeof(event), &output_length, monitor_lines);
  json_append(event, sizeof(event), &output_length, ",\"input_length\":");
  json_append_number(event, sizeof(event), &output_length, input_linelen);
  json_append(event, sizeof(event), &output_length, "}");
  gui_send(event);
}

static int
gui_valid_channel(long channel)
{
  return channel >= 0 && channel < tnc_channels;
}

static void
gui_result(long id, const char *state)
{
  char response[512];
  size_t length = 0;

  json_append(response, sizeof(response), &length, "{\"type\":\"result\",\"id\":");
  json_append_number(response, sizeof(response), &length, id);
  json_append(response, sizeof(response), &length, ",\"state\":");
  json_append_string(response, sizeof(response), &length, state, -1);
  json_append(response, sizeof(response), &length, "}");
  gui_send(response);
}

static void
gui_process_message(const char *message)
{
  char type[32];
  char call[257];
  char data[2048];
  long id = 0;
  long channel = 0;
  long version = 0;
  int result;

  json_get_integer(message, "id", &id);
  if (!json_get_string(message, "type", type, sizeof(type))) {
    gui_error(id, "message requires a string type");
    return;
  }
  if (strcmp(type, "hello") == 0) {
    if (!json_get_integer(message, "version", &version) || version != 1) {
      gui_error(id, "unsupported protocol version");
      return;
    }
    gui_result(id, "ready");
    gui_snapshot(0);
    gui_replay_history();
    return;
  }
  if (strcmp(type, "snapshot") == 0) {
    gui_snapshot(id);
    return;
  }
  if (strcmp(type, "select") == 0) {
    if (!json_get_integer(message, "channel", &channel) ||
        !gui_valid_channel(channel)) {
      gui_error(id, "invalid channel");
      return;
    }
    sel_connect(channel);
    gui_result(id, "selected");
    return;
  }
  if (strcmp(type, "mode") == 0) {
    char mode[16];

    if (!json_get_string(message, "mode", mode, sizeof(mode))) {
      gui_error(id, "mode requires a string");
      return;
    }
    if (strcmp(mode, "monitor") == 0)
      sel_monitor();
    else if (strcmp(mode, "command") == 0)
      sel_command();
    else {
      gui_error(id, "unknown mode");
      return;
    }
    gui_result(id, "selected");
    return;
  }
  if (strcmp(type, "backend") == 0) {
    if (!backend_enabled()) {
      gui_error(id, "dual backend is not configured");
      return;
    }
    gui_switch_backend();
    gui_result(id, "switched");
    gui_snapshot(0);
    return;
  }
  if (strcmp(type, "command") == 0) {
    char command[2048];

    if (!json_get_string(message, "data", command, sizeof(command))) {
      gui_error(id, "command requires string data");
      return;
    }
    cmd_input(act_channel, M_COMMAND, command, strlen(command), 0);
    gui_result(id, "accepted");
    return;
  }
  if (!json_get_integer(message, "channel", &channel) ||
      !gui_valid_channel(channel)) {
    gui_error(id, "invalid channel");
    return;
  }
  if (strcmp(type, "input") == 0) {
    int i;

    if (!json_get_string(message, "data", data, sizeof(data))) {
      gui_error(id, "input requires string data");
      return;
    }
    sel_connect(channel);
    for (i = 0; data[i] != '\0'; i++)
      keyboard_server(&act_state, data + i);
    {
      char newline = LF;

      keyboard_server(&act_state, &newline);
    }
    gui_result(id, "accepted");
    return;
  }
  if (strcmp(type, "connect") == 0) {
    if (!json_get_string(message, "call", call, sizeof(call)) || call[0] == '\0') {
      gui_error(id, "connect requires a call");
      return;
    }
    cmd_xconnect_ext(0, 0, 0, channel, strlen(call), M_CMDSCRIPT, call);
    gui_result(id, "accepted");
    return;
  }
  if (strcmp(type, "disconnect") == 0) {
    result = queue_cmd_data(channel, X_COMM, 1, M_CMDSCRIPT, "D");
    gui_result(id, result == 0 ? "accepted" : "queue-error");
    return;
  }
  if (strcmp(type, "send") == 0) {
    if (!json_get_string(message, "data", data, sizeof(data))) {
      gui_error(id, "send requires string data");
      return;
    }
    if (ch_stat[channel].conn_state != CS_CONN) {
      gui_error(id, "channel is not connected");
      return;
    }
    result = queue_cmd_data(channel, X_DATA, strlen(data), 0, data);
    gui_result(id, result == 0 ? "accepted" : "queue-error");
    return;
  }
  gui_error(id, "unknown message type");
}

static void
gui_channel_state(int channel)
{
  char event[1024];
  size_t length = 0;

  json_append(event, sizeof(event), &length, "{\"type\":\"channel\",\"channel\":");
  gui_channel_response(event, sizeof(event), &length, channel);
  json_append(event, sizeof(event), &length, "}");
  gui_send(event);
}

void
gui_frontend_start(void)
{
  int channel;

  input_length = 0;
  for (channel = 0; channel < tnc_channels && channel < 256; channel++) {
    last_connection_state[channel] = ch_stat[channel].conn_state;
    last_unread[channel] = ch_stat[channel].not_disp;
    strcpy(last_call[channel], ch_stat[channel].call);
  }
  gui_snapshot(0);
  gui_replay_history();
  gui_layout_update();
}

void
gui_frontend_close(void)
{
  input_length = 0;
}

void
gui_frontend_receive(char ch)
{
  if (ch == '\n' || ch == '\r') {
    if (input_length > 0) {
      input_buffer[input_length] = '\0';
      gui_process_message(input_buffer);
      input_length = 0;
    }
    return;
  }
  if (input_length + 1 >= (int)sizeof(input_buffer)) {
    input_length = 0;
    gui_error(0, "message too large");
    return;
  }
  input_buffer[input_length++] = ch;
}

void
gui_frontend_tick(void)
{
  int channel;

  for (channel = 0; channel < tnc_channels && channel < 256; channel++) {
    if (last_connection_state[channel] != ch_stat[channel].conn_state ||
        strcmp(last_call[channel], ch_stat[channel].call) != 0 ||
        last_unread[channel] != ch_stat[channel].not_disp) {
      gui_channel_state(channel);
      last_connection_state[channel] = ch_stat[channel].conn_state;
      last_unread[channel] = ch_stat[channel].not_disp;
      strcpy(last_call[channel], ch_stat[channel].call);
    }
  }
}

static void
gui_channel_data_role(int channel, const char *data, int length,
                      const char *role)
{
  char event[GUI_MAX_MESSAGE];
  size_t output_length = 0;

  json_append(event, sizeof(event), &output_length,
              "{\"type\":\"data\",\"channel\":");
  json_append_number(event, sizeof(event), &output_length, channel);
  json_append(event, sizeof(event), &output_length, ",\"data\":");
  json_append_string(event, sizeof(event), &output_length, data, length);
  json_append(event, sizeof(event), &output_length, ",\"role\":");
  json_append_string(event, sizeof(event), &output_length, role, -1);
  json_append(event, sizeof(event), &output_length, "}");
  gui_send(event);
}

void
gui_channel_data(int channel, const char *data, int length)
{
  gui_channel_data_role(channel, data, length, "received");
}

void
gui_channel_sent_data(int channel, const char *data, int length)
{
  gui_channel_data_role(channel, data, length, "sent");
}

void
gui_monitor_data(const char *data, int length, const char *role)
{
  char event[GUI_MAX_MESSAGE];
  char tagged[GUI_MAX_MESSAGE];
  size_t output_length = 0;
  const char *payload = data;
  int payload_length = length;

  tagged[0] = '\0';
  if (strcmp(role, "header") == 0 && backend_enabled() &&
      strncmp(data, "[CB] ", 5) != 0 &&
      strncmp(data, "[HAM] ", 6) != 0) {
    int prefix_length = snprintf(tagged, sizeof(tagged), "[%s] ",
                                 backend_names[backend_current()]);
    if (prefix_length > 0 && prefix_length + length < (int)sizeof(tagged)) {
      memcpy(tagged + prefix_length, data, length);
      payload = tagged;
      payload_length = prefix_length + length;
    }
  }

  json_append(event, sizeof(event), &output_length,
              "{\"type\":\"monitor\",\"data\":");
  json_append_string(event, sizeof(event), &output_length,
                     payload, payload_length);
  json_append(event, sizeof(event), &output_length, ",\"role\":");
  json_append_string(event, sizeof(event), &output_length, role, -1);
  if (backend_enabled()) {
    json_append(event, sizeof(event), &output_length, ",\"backend\":");
    json_append_string(event, sizeof(event), &output_length,
                       backend_names[backend_current()], -1);
  }
  json_append(event, sizeof(event), &output_length, "}");
  gui_send(event);
}

void
gui_input_data(int channel, const char *data, int length)
{
  char event[GUI_MAX_MESSAGE];
  size_t output_length = 0;

  json_append(event, sizeof(event), &output_length,
              "{\"type\":\"input\",\"channel\":");
  json_append_number(event, sizeof(event), &output_length, channel);
  json_append(event, sizeof(event), &output_length, ",\"data\":");
  json_append_string(event, sizeof(event), &output_length, data, length);
  json_append(event, sizeof(event), &output_length, "}");
  gui_send(event);
}
