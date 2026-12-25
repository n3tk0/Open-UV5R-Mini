/* Stand-ins for the parts of JieLi's controller library that this firmware leaves out: its classic link layer and link manager
 * (lmp, bredr_link, link_bulk, link_task, hci_controller). bt_ctl.c is the classic controller here. The library's task code
 * (btctrler_task) still names these in code paths that never run in this build: classic is off in the library (no
 * btctrler_task_init_bredr call, no standard HCI), so every one returns 0 or does nothing.
 * Only built with ENABLE_BT_CLASSIC=1. */

#if BT_CLASSIC_ENABLE

#define STUB(name) int name(void); int name(void) { return 0; }

STUB(bredr_close_all_scan)
STUB(bredr_goto_background)
STUB(bredr_link_check_used)
STUB(bredr_link_close)
STUB(bredr_rx_bulk_empty)
STUB(bredr_rx_bulk_resume)
STUB(bredr_rx_bulk_suspend)
STUB(bredr_rx_remain_bulk_empty)
STUB(bredr_tx_bulk_empty)
STUB(hci_lmp_controller_baseband_cmd_handler)
STUB(hci_lmp_informational_parameters_cmd_handler)
STUB(hci_lmp_link_control_cmd_handler)
STUB(hci_lmp_link_policy_cmd_handler)
STUB(hci_lmp_status_parameters_cmd_handler)
STUB(hci_lmp_testing_cmd_handler)
STUB(hci_lmp_vendor_cmd_handler)
STUB(bredr_link_init)
STUB(link_bulk_init)
STUB(lmp_esco_conn_for_handle)
STUB(lmp_init)
STUB(lmp_hci_send_packet_standard)
STUB(link_change_bulk_init)
STUB(link_change_rx_bulk_size)
STUB(link_task_close_all)
STUB(link_task_schedule_resume)
STUB(lmp_conn_for_address)
STUB(lmp_conn_for_handle)
STUB(lmp_conn_resume)
STUB(lmp_conn_suspend)
STUB(lmp_event_handler)
STUB(lmp_get_conn_num)
STUB(lmp_hci_cmd_handler)
STUB(lmp_hci_cmd_to_conn_handler)
STUB(lmp_tx_suspend)
STUB(bredr_fcc_init)
STUB(tws_le_acc_generation)
STUB(lmp_hci_disconnect)
STUB(lmp_hci_read_remote_version_information)
STUB(lmp_reset)
STUB(get_idle_task_state)
STUB(tws_phone_ble_link_disconnection)
STUB(bredr_fcc_set_param)
STUB(tws_link_ble_slave_conn_establish_handler)
STUB(tws_link_ble_slave_conn_establish_probe_handler)
STUB(tws_link_get_ble_role_slave)
STUB(tws_phone_ble_link_connection)
STUB(link_rand_page_enable)
STUB(bredr_read_slot_clk)

#endif /* BT_CLASSIC_ENABLE */
