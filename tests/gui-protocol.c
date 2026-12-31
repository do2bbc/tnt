#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../src/tnt.h"

int tnc_channels = 2;
int act_channel = 1;
int act_state = 1;
int act_mode = M_CONNECT;
int input_linelen = 80;
int LINES = 56;
int COLS = 146;
int scr_divide = 5;
int lines_moncon = 10;
char backend_names[2][16] = {"CB", "HAM"};
static int replay_count;
struct channel_stat *ch_stat;

void
gui_replay_history(void)
{
  replay_count++;
}

static char output[16384];
static size_t output_length;
static int connect_channel;
static char connect_call[257];
static int queue_channel;
static char queue_code;
static char queue_data[257];
static int selected_channel = -1;
static int selected_mode;
static char command_data[257];
static char typed_data[257];
static int typed_length;
static int backend_switches;

int
backend_enabled(void)
{
  return 1;
}

const char *
backend_channel_name(int channel)
{
  (void)channel;
  return "CB";
}

int
backend_current(void)
{
  return 0;
}

void
gui_switch_backend(void)
{
  backend_switches++;
}

void
keyboard_server(int *state, char *ch)
{
  (void)state;
  assert(typed_length + 1 < (int)sizeof(typed_data));
  typed_data[typed_length++] = *ch;
}

void
sel_connect(int channel)
{
  selected_channel = channel;
  act_channel = channel;
}

void
sel_command(void)
{
  selected_mode = M_COMMAND;
}

void
sel_monitor(void)
{
  selected_mode = M_MONITOR;
}

void
cmd_input(int channel, int mode, char *str, int len, int flag)
{
  (void)channel;
  (void)mode;
  (void)flag;
  assert((size_t)len < sizeof(command_data));
  memcpy(command_data, str, len);
  command_data[len] = '\0';
}

void
write_frontend_packet(char *buffer, int length)
{
  assert(output_length + (size_t)length < sizeof(output));
  memcpy(output + output_length, buffer, length);
  output_length += length;
}

int
queue_cmd_data(int channel, char code, int len, int flag, char *data)
{
  (void)flag;
  queue_channel = channel;
  queue_code = code;
  assert((size_t)len < sizeof(queue_data));
  memcpy(queue_data, data, len);
  queue_data[len] = '\0';
  return 0;
}

void
cmd_xconnect_ext(int par1, int par2, int par3, int channel, int len,
                 int mode, char *str)
{
  (void)par1;
  (void)par2;
  (void)par3;
  (void)mode;
  connect_channel = channel;
  assert((size_t)len < sizeof(connect_call));
  memcpy(connect_call, str, len);
  connect_call[len] = '\0';
}

#include "../src/gui.c"

static void
reset_output(void)
{
  output_length = 0;
  output[0] = '\0';
}

static void
receive(const char *message)
{
  const char *position = message;

  while (*position != '\0')
    gui_frontend_receive(*position++);
  gui_frontend_receive('\n');
}

int
main(void)
{
  struct channel_stat channels[2] = {{0}};

  ch_stat = channels;
  strcpy(ch_stat[0].mycall, "DO2BBC");
  strcpy(ch_stat[1].call, "DB0TNT");

  gui_frontend_start();
  assert(replay_count == 1);
  assert(strstr(output, "\"type\":\"layout\",\"rows\":56,\"cols\":146,"
                "\"input_lines\":8,\"output_lines\":36,"
                "\"status_lines\":1,\"monitor_lines\":10") != NULL);
  assert(strstr(output, "\"type\":\"snapshot\"") != NULL);
  assert(strstr(output, "\"id\":0,\"state\":\"disconnected\"") != NULL);
  assert(strstr(output, "\"call\":\"DB0TNT\"") != NULL);
  assert(strstr(output, "\"unread\":false") != NULL);
  assert(strstr(output, "\"active_channel\":1") != NULL);

  reset_output();
  receive("{\"type\":\"snapshot\",\"id\":7}");
  assert(strstr(output, "\"type\":\"snapshot\",\"id\":7") != NULL);

  reset_output();
  receive("{\"type\":\"connect\",\"id\":8,\"channel\":1,\"call\":\"DB0ABC\"}");
  assert(connect_channel == 1);
  assert(strcmp(connect_call, "DB0ABC") == 0);
  assert(strstr(output, "\"id\":8,\"state\":\"accepted\"") != NULL);

  reset_output();
  receive("{\"type\":\"send\",\"id\":9,\"channel\":1,\"data\":\"hello\\\\r\"}");
  assert(strstr(output, "\"message\":\"channel is not connected\"") != NULL);

  ch_stat[1].conn_state = CS_CONN;
  reset_output();
  gui_frontend_tick();
  assert(strstr(output, "\"type\":\"channel\"") != NULL);
  assert(strstr(output, "\"state\":\"connected\"") != NULL);

  reset_output();
  receive("{\"type\":\"send\",\"id\":10,\"channel\":1,\"data\":\"hello\\\\r\"}");
  assert(queue_channel == 1);
  assert(queue_code == X_DATA);
  assert(strcmp(queue_data, "hello\r") == 0);

  reset_output();
  receive("{\"type\":\"disconnect\",\"id\":11,\"channel\":1}");
  assert(queue_channel == 1);
  assert(queue_code == X_COMM);
  assert(strcmp(queue_data, "D") == 0);

  reset_output();
  receive("{\"type\":\"select\",\"id\":12,\"channel\":0}");
  assert(selected_channel == 0);
  assert(act_channel == 0);

  reset_output();
  receive("{\"type\":\"mode\",\"id\":13,\"mode\":\"monitor\"}");
  assert(selected_mode == M_MONITOR);

  reset_output();
  receive("{\"type\":\"command\",\"id\":14,\"data\":\"VERSION\"}");
  assert(strcmp(command_data, "VERSION") == 0);

  reset_output();
  typed_length = 0;
  receive("{\"type\":\"input\",\"id\":15,\"channel\":1,\"data\":\"hello\"}");
  typed_data[typed_length] = '\0';
  assert(strcmp(typed_data, "hello\n") == 0);

  reset_output();
  receive("{\"type\":\"backend\",\"id\":16}");
  assert(backend_switches == 1);

  reset_output();
  gui_channel_data(1, "\"line\"\r", 8);
  assert(strstr(output, "\"data\":\"\\\"line\\\"\\r\"") != NULL);
  assert(strstr(output, "\"role\":\"received\"") != NULL);

  reset_output();
  gui_channel_sent_data(1, "sent\r", 5);
  assert(strstr(output, "\"role\":\"sent\"") != NULL);

  reset_output();
  gui_status_line("channel", 1, "CB01 Stat:connected", 19, 0x4f);
  assert(strstr(output, "\"type\":\"status\"") != NULL);
  assert(strstr(output, "\"kind\":\"channel\"") != NULL);
  assert(strstr(output, "\"attribute\":79") != NULL);

  reset_output();
  gui_monitor_data("1: DB0TNT > DO2BBC", 18, "header");
  assert(strstr(output, "\"type\":\"monitor\"") != NULL);
  assert(strstr(output, "\"role\":\"header\"") != NULL);
  assert(strstr(output, "\"backend\":\"CB\"") != NULL);

  reset_output();
  gui_monitor_data("payload", 7, "payload");
  assert(strstr(output, "\"data\":\"payload\"") != NULL);
  assert(strstr(output, "\"role\":\"payload\"") != NULL);
  assert(strstr(output, "\"data\":\"[CB] payload\"") == NULL);
  assert(strstr(output, "\"data\":\"[CB] 1: DB0TNT > DO2BBC\"") != NULL);

  reset_output();
  gui_input_data(1, "VERSION\r", 8);
  assert(strstr(output, "\"type\":\"input\"") != NULL);

  reset_output();
  gui_channel_data(1, "M\xfcnchen\r", 9);
  assert(strstr(output, "\"data\":\"M\\u00fcnchen\\r\"") != NULL);

  gui_frontend_close();
  puts("gui protocol ok");
  return 0;
}
