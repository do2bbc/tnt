#ifndef TNT_GUI_H
#define TNT_GUI_H

void gui_frontend_start(void);
void gui_frontend_close(void);
void gui_frontend_receive(char ch);
void gui_frontend_tick(void);
void gui_channel_data(int channel, const char *data, int length);
void gui_channel_sent_data(int channel, const char *data, int length);
void gui_input_data(int channel, const char *data, int length);
void gui_monitor_data(const char *data, int length, const char *role);
void gui_replay_history(void);
void gui_status_update(void);
void gui_layout_update(void);

#endif
