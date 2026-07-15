/*****************************************************************/ /**
* @file at_demo_cmd.c
* @brief
* @author larson.li@quectel.com
* @date 2025-05-14
*
* @copyright Copyright (c) 2023 Quectel Wireless Solution, Co., Ltd.
* All Rights Reserved. Quectel Wireless Solution Proprietary and Confidential.
*
* @par EDIT HISTORY FOR MODULE
* <table>
* <tr><th>Date <th>Version <th>Author <th>Description"
* <tr><td>2023-06-13 <td>1.0 <td>Larson.Li <td> Init
* </table>
**********************************************************************/
#include "qosa_sys.h"
#include "qosa_def.h"
#include "qosa_log.h"
#include "qosa_at_cmd.h"
#include "qosa_at_param.h"
#include "qosa_center_task.h"
#include "qosa_watermark.h"
#include "at_demo.h"

#include <stdlib.h>
#include <string.h>
/*===========================================================================
 *  Macro Definition
 ===========================================================================*/

#define QOS_LOG_TAG                       LOG_TAG

// Edit mode timeout in seconds
#define QAPP_TEST_EDIT_TIMEOUT            10

/** Maximum cache space for exampleraw receive/transmit watermark */
#define QAPP_AT_DEMO_WATERMARK_LIMIT      (5120)
#define QAPP_AT_DEMO_WATERMARK_LOW_LIMIT  (1024)
#define QAPP_AT_DEMO_WATERMARK_HIGH_LIMIT (4096)

/*===========================================================================
 *  enum struct
 ===========================================================================*/

/**
 * @enum qapp_test_msg_e
 * @brief Define partial message events
 */
typedef enum
{
    QAPP_EXAMPLES_FROM_SIO_DATA_CMD,  /*!< Data read from SIO */
    QAPP_EXAMPLES_TO_SIO_DATA_CMD,    /*!< Write data to SIO */
    QAPP_EXAMPLES_EDIT_MODE_TIME_MSG, /*!< EDIT timeout exit event */
    QAPP_EXAMPLES_DATA_MODE_ESCAPE,   /*!< Data mode ESCAPE exit */

    QAPP_EXAMPLES_RSP_MAX
} qapp_test_msg_e;

/**
 * @struct qapp_test_edit_mode_t
 * @brief Parameters required when entering edit mode, add or remove as needed
 */
typedef struct
{
    qosa_at_dev_type_e dev_port;   /*!< Corresponding opened handle */
    qosa_uint32_t      want_size;  /*!< Expected total length to obtain */
    qosa_uint32_t      used;       /*!< Currently received length */
    qosa_uint8_t      *data;       /*!< Location to store received data */
    qosa_timer_t       edit_timer; /*!< Maximum timeout timer for edit mode */
} qapp_test_edit_mode_t;

/**
 * @struct unir_http_data_mode_ctrl_t
 * @brief Data mode control block
 */
typedef struct
{
    qosa_at_dev_type_e      dev_hd;         /*!< Corresponding AT command channel handle */
    qosa_buffer_watermark_t rx_wm_ptr;      /*!< RX sio watermark */
    qosa_q_type_t           from_sio_q;     /*!< RX wm linked list */
    qosa_buffer_block_t    *current_rx_ptr; /*!< Current item retrieved from Watermark */
    qosa_buffer_watermark_t tx_wm_ptr;      /*!< TX sio watermark */
    qosa_q_type_t           to_sio_q;       /*!< TX wm linked list */
    qosa_buffer_block_t    *current_tx_ptr; /*!< Current item retrieved from Watermark */

} unir_test_data_mode_t;

/**
 * @brief Test message structure definition
 *
 * This structure is used to encapsulate basic information of test messages, containing message ID and message parameters
 */
typedef struct
{
    qapp_test_msg_e msgid; /**< Message ID, used to identify message type */
    void           *argv;  /**< Message parameter pointer, pointing to specific message data */
} qapp_test_msg_t;

/*===========================================================================
 *  Variate
 ===========================================================================*/
/* Global variable definitions for application test task related data structures */
static unir_test_data_mode_t *g_data_mode = QOSA_NULL; /* Test data mode pointer */

static void                   unir_examples_data_mode_escape(void);
static qosa_at_sio_dev_mode_e unir_examples_escape_sequence_handler(qosa_at_dev_type_e dev_port, void *argv);
static void                   unir_examples_dtr_changed_sig_handler(qosa_at_dev_type_e dev_port, qosa_bool_t dtr_status, void *argv);
static void                   unir_examples_data_mode_escape(void);
static void                   unir_examples_at_rx_tx_watermark_deinit(unir_test_data_mode_t *data_mode_ptr);
static void                   unir_examples_recv_sio_data(void *argv);

/*===========================================================================
 *  Notes:
 * 1.Do not perform time-consuming tasks in AT, if there are time-consuming tasks, create a separate task and complete them in the task.
 * 2.AT naming should reflect business functions and be single, do not duplicate with other ATs, otherwise AT cannot execute normally
 ===========================================================================*/

/**
 * Events to be handled after entering transparent transmission mode: +++ events and dtr events
 */
static qosa_at_sio_func_tbl_t unir_examples_sio_func_tabl = {unir_examples_escape_sequence_handler, unir_examples_dtr_changed_sig_handler, QOSA_NULL};

/**
 * @brief Send events to AT task for processing
 *
 * @param cmd_id Command ID, identifying specific event type
 * @param argv Event parameter pointer, pointing to event-related data
 *
 * @return No return value
 */
static void unir_examples_event_to_center(qapp_test_msg_e cmd_id, void *argv)
{
    qapp_test_msg_t *resp_info_para = QOSA_NULL;

    // Allocate memory for message structure
    resp_info_para = (qapp_test_msg_t *)qosa_malloc(sizeof(qapp_test_msg_t));
    if (resp_info_para == QOSA_NULL)
    {
        QLOGE("err");
        return;
    }

    // Fill message content
    resp_info_para->msgid = cmd_id;
    resp_info_para->argv = argv;

    QLOGD("cmd_id=%d", cmd_id);
    // Send message to center processing module, customers can use QOSA_CENTER_EVENT_APPS_USE_RESERVER0_CMD and subsequent events
    qosa_center_send_cmd(QOSA_CENTER_EVENT_APPS_USE_RESERVER0_CMD, (void *)resp_info_para);
}

/**
 * @brief All characters received by AT parser will arrive at this CB after entering edit mode and then be released
 *
 * @param[in] qosa_uint8_t * buff
 *          - Received character content
 *
 * @param[in] qosa_uint32_t buff_len
 *         - Received character length
 *
 * @param[in] void * argv
 *         - User parameter
 *
 * @return qosa_uint32_t
 *        - Return actual extracted length
 */
static qosa_uint32_t unir_examples_edit_mode_cb(qosa_uint8_t *buff, qosa_uint32_t buff_len, void *argv)
{
    qapp_test_edit_mode_t *edit_ptr = (qapp_test_edit_mode_t *)argv;
    qosa_uint32_t          i = 0;
    qosa_uint8_t           ch = 0;
    qosa_bool_t            is_finish = QOSA_FALSE;

    // Traverse each character in receive buffer and store in edit structure
    // Users can process received characters individually according to their needs, such as handling special key values esc, ctrl+z, etc.
    for (i = 0; i < buff_len; i++)
    {
        ch = buff[i];
        edit_ptr->data[edit_ptr->used] = ch;
        edit_ptr->used++;

        if (edit_ptr->used >= edit_ptr->want_size)
        {
            is_finish = QOSA_TRUE;
        }
    }

    // When data reception is complete, clean up related resources and exit edit mode
    if (is_finish)
    {
        QLOGV("finish");
        // Stop and delete timer
        if (qosa_timer_is_running(edit_ptr->edit_timer) == QOSA_TRUE)
        {
            qosa_timer_stop(edit_ptr->edit_timer);
        }
        qosa_timer_delete(edit_ptr->edit_timer);
        // Exit edit mode
        qosa_at_exit_edit_mode(edit_ptr->dev_port);
        // Report OK
        qosa_at_resp_ok(edit_ptr->dev_port);
        // Release resources
        qosa_free(edit_ptr->data);
        qosa_free(edit_ptr);
    }

    return buff_len;
}

/**
 * @brief Edit mode timeout callback function
 *
 * When edit operation times out, this function will be called. It forwards timeout event to center event handler.
 *
 * @param argv Parameter pointer passed to callback function, usually containing timeout-related context information
 *
 * @return No return value
 */
static void unir_examples_edit_timeout_cb(void *argv)
{
    unir_examples_event_to_center(QAPP_EXAMPLES_EDIT_MODE_TIME_MSG, argv);
}

/**
 * @brief Function to enter edit mode, used to initialize related resources and start edit process.
 *
 * This function parses AT command parameters, allocates memory resources required for editing, creates and starts timer,
 * finally calls underlying interface to enter edit mode.
 *
 * @param cmd Pointer to AT command structure, containing command parameters and device port information.
 *            - cmd->params[0]: Edit data length parameter (range 1~1024).
 *            - cmd->dev_port:  Device port identifier.
 *
 * @return QOSA_OK Successfully entered edit mode;
 *         QOSA_ERROR_NO_MEMORY Memory allocation failed;
 *         QOSA_ERROR_PARAM_INVALID Parameter invalid;
 *         QOSA_ERROR_GENERAL Failed to enter edit mode.
 */
static qosa_common_error_e unir_examples_edit_enter(qosa_at_cmd_t *cmd)
{
    qosa_bool_t            paramok = QOSA_TRUE;
    qapp_test_edit_mode_t *edit_ptr = QOSA_NULL;
    qosa_uint32_t          data_len = 0;
    int                    ret = 0;

    // Allocate memory for edit mode context structure
    edit_ptr = qosa_malloc(sizeof(qapp_test_edit_mode_t));
    if (edit_ptr == QOSA_NULL)
    {
        QLOGE("mem err");
        return QOSA_ERROR_NO_MEMORY;
    }
    qosa_memset(edit_ptr, 0, sizeof(qapp_test_edit_mode_t));

    // Get and validate edit data length parameter, limit range to 1~1024
    data_len = qosa_at_param_uint_in_range(cmd->params[0], 1, 1024, &paramok);
    if (!paramok)
    {
        qosa_free(edit_ptr);
        return QOSA_ERROR_PARAM_INVALID;
    }

    // Initialize edit context parameters
    edit_ptr->dev_port = cmd->dev_port;
    edit_ptr->want_size = data_len;

    // Allocate actual edit data buffer memory
    edit_ptr->data = qosa_malloc(data_len);
    if (edit_ptr->data == QOSA_NULL)
    {
        qosa_free(edit_ptr);
        return QOSA_ERROR_NO_MEMORY;
    }
    qosa_memset(edit_ptr->data, 0, data_len);

    // Create timer (if not created yet), used to control edit timeout
    if (edit_ptr->edit_timer == QOSA_NULL)
    {
        qosa_timer_create(&edit_ptr->edit_timer, unir_examples_edit_timeout_cb, edit_ptr);
    }

    // Start timer, timeout time is QAPP_TEST_EDIT_TIMEOUT seconds
    qosa_timer_start(edit_ptr->edit_timer, QAPP_TEST_EDIT_TIMEOUT * 1000, 0);

    QLOGV("...");
    // Call underlying interface to enter edit mode
    ret = qosa_at_enter_edit_mode(cmd->dev_port, unir_examples_edit_mode_cb, edit_ptr);
    if (ret != 0)
    {
        QLOGE("...");
        // If entry fails, clean up resources
        qosa_timer_stop(edit_ptr->edit_timer);
        qosa_timer_delete(edit_ptr->edit_timer);
        qosa_free(edit_ptr->data);
        qosa_free(edit_ptr);
        return QOSA_ERROR_GENERAL;
    }

    return QOSA_OK;
}

/**
 * @brief AT command result processing function
 *
 * This function is used to process AT command execution result callbacks, executing corresponding processing logic based on different message IDs.
 * Mainly handles edit mode timeout and data mode exit situations.
 *
 * @param cmd AT command event type (currently unused)
 * @param argv Pointer to AT command result data
 *
 * @return No return value
 */
void unir_examples_at_result_handler(qosa_center_cmd_event_enum_e cmd, void *argv)
{
    qapp_test_msg_t       *resp_ptr = QOSA_NULL;
    qapp_test_edit_mode_t *edit_ptr = QOSA_NULL;
    QOSA_UNUSED(cmd);

    // Check input parameter validity
    if (argv == QOSA_NULL)
    {
        return;
    }

    resp_ptr = (qapp_test_msg_t *)argv;
    QLOGD("cmd_id=%d ", resp_ptr->msgid);

    // Execute different processing logic based on message ID
    switch (resp_ptr->msgid)
    {
        // Process edit mode timeout message
        case QAPP_EXAMPLES_EDIT_MODE_TIME_MSG:
            edit_ptr = (qapp_test_edit_mode_t *)resp_ptr->argv;

            // Stop and delete edit mode timer
            qosa_timer_stop(edit_ptr->edit_timer);
            qosa_timer_delete(edit_ptr->edit_timer);

            // If currently not in command mode, exit edit mode
            if (qosa_at_get_is_cmd_mode(edit_ptr->dev_port) == QOSA_FALSE)
            {
                qosa_at_exit_edit_mode(edit_ptr->dev_port);
            }

            // Send AT command execution success response
            qosa_at_resp_ok(edit_ptr->dev_port);

            // Release edit mode related resources
            qosa_free(edit_ptr->data);
            qosa_free(edit_ptr);
            break;
        // Process data mode exit message
        case QAPP_EXAMPLES_DATA_MODE_ESCAPE:
            unir_examples_data_mode_escape();
            break;
        case QAPP_EXAMPLES_FROM_SIO_DATA_CMD:
            unir_examples_recv_sio_data(resp_ptr->argv);
            break;
        case QAPP_EXAMPLES_TO_SIO_DATA_CMD:
            break;
        default:
            break;
    }

    // Release memory
    qosa_free(resp_ptr);
    QLOGV("cmd_id exit");
}

/**
 * @brief AT+QEXAMPLETEST
 * @ Here is an example of how to use edit mode
 */
/**
 * @brief Process AT command "AT+QEXAMPLEEDIT" execution logic, supporting set, test, read and execute operations.
 *
 * Execute corresponding processing flow based on command type (SET/TEST/READ/EXE).
 *
 * @param[in] cmd Pointer to AT command structure, containing command type, parameters and other information.
 */
void unir_exec_example_qexampleedit_cmd(qosa_at_cmd_t *cmd)
{
    char                resp[128] = {0};
    qosa_common_error_e ret = QOSA_OK;

    // Branch processing based on command type
    switch (cmd->type)
    {
        // SET command: Try to enter edit mode, e.g. at+qexampletest=10
        case QOSA_AT_CMD_SET: {
            // Check if parameter count is 1, otherwise return parameter invalid error
            if (cmd->param_count != 1)
            {
                qosa_at_resp_cme_error(cmd->dev_port, QOSA_ERR_AT_CME_PARAM_INVALID);
                return;
            }
            // Call enter edit mode interface
            ret = unir_examples_edit_enter(cmd);
            if (ret == QOSA_OK)
            {
                // If successful, output prompt >
                qosa_at_resp_cmd_out_put_prompt(cmd->dev_port, 0);
            }
            else
            {
                // If failed, return parameter invalid error
                qosa_at_resp_cme_error(cmd->dev_port, QOSA_ERR_AT_CME_PARAM_INVALID);
            }
            return;
        }
        break;

        // TEST command: Return OK response
        case QOSA_AT_CMD_TEST: {
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, QOSA_NULL, 1);
        }
        break;

        // READ command: Return empty response
        case QOSA_AT_CMD_READ: {
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, QOSA_NULL, 1);
        }
        break;

        // EXE command: Return OK response
        case QOSA_AT_CMD_EXE: {
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, resp, 1);
        }
        break;

        // Unsupported command type, return operation not supported error
        default:
            QOSA_RETURN_CME_ERR(cmd->dev_port, QOSA_ERR_AT_CME_OPERATION_NOT_SUPPORTED);
            break;
    }
}

/**
 * @brief Process AT command +QEXAMPLEHELLO execution function.
 *
 * This function makes corresponding processing based on incoming AT command type (set, test, read, execute),
 * and returns corresponding response results.
 *
 * @param cmd Pointer to qosa_at_cmd_t structure, containing parsed AT command information.
 *            - type: Command type (such as set, read, etc.)
 *            - params: Parameter list
 *            - param_count: Parameter count
 *            - dev_port: Device port information, used for response output
 */
void unir_exec_example_qexamplehello_cmd(qosa_at_cmd_t *cmd)
{
    char          resp[128] = {0};       // Response string buffer
    char         *test_str = QOSA_NULL;  // Store first string parameter
    qosa_bool_t   paramok = QOSA_TRUE;   // Parameter validity flag
    qosa_uint32_t num = 0;               // Store second integer parameter

    switch (cmd->type)
    {
        case QOSA_AT_CMD_SET: {
            // Set command processing branch, e.g. input at+qexamplehello="cfg",10

            // Get first string parameter
            test_str = (char *)qosa_at_param_string(cmd->params[0], &paramok);
            if (!paramok)
            {
                // Return error when parameter is invalid
                qosa_at_resp_cme_error(cmd->dev_port, QOSA_ERR_AT_CME_PARAM_INVALID);
                return;
            }

            // If second parameter exists, get integer parameter
            if (cmd->param_count == 2)
            {
                num = qosa_at_param_uint(cmd->params[1], &paramok);
                if (!paramok)
                {
                    // Return error when parameter is invalid
                    qosa_at_resp_cme_error(cmd->dev_port, QOSA_ERR_AT_CME_PARAM_INVALID);
                    return;
                }
            }

            // Construct and return set command response
            qosa_snprintf(resp, sizeof(resp), "+QEXAMPLEHELLO: \"%s\",%d", test_str, num);
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, resp, 1);
        }
        break;

        case QOSA_AT_CMD_TEST: {
            // Test command processing branch, e.g. input at+qexamplehello=?
            qosa_snprintf(resp, sizeof(resp), "%s", "+QEXAMPLEHELLO: \"test_str\",<num>");
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, resp, 1);
        }
        break;

        case QOSA_AT_CMD_READ: {
            // Read command processing branch, e.g. input at+qexamplehello?
            qosa_snprintf(resp, sizeof(resp), "%s", "+QEXAMPLEHELLO: Hello World!");
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, resp, 1);
        }
        break;

        case QOSA_AT_CMD_EXE: {
            // Execute command processing branch, e.g. input at+qexamplehello
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, resp, 1);
        }
        break;

        default:
            // Unsupported command type, return operation not supported error
            QOSA_RETURN_CME_ERR(cmd->dev_port, QOSA_ERR_AT_CME_OPERATION_NOT_SUPPORTED);
            break;
    }
}

/**
 * @brief Process AT command transparent transmission mode +++
 *
 * When device is in data transparent transmission mode, this function is called when specific string (+++) is detected.
 * There should be no data input 1 second before and 1 second after +++, otherwise it will be treated as data processing and will not exit transparent transmission mode
 *
 * @param dev_port Device port type, identifying which device triggered escape sequence
 * @param argv Additional parameter pointer, not used in this function
 *
 * @return qosa_at_sio_dev_mode_e Return device mode status
 *         - QOSA_AT_SIO_NON: Non-transparent transmission mode or does not process this escape sequence
 */
static qosa_at_sio_dev_mode_e unir_examples_escape_sequence_handler(qosa_at_dev_type_e dev_port, void *argv)
{
    QOSA_UNUSED(argv);
    QLOGV("enter");

    // Check if currently in valid data transparent transmission mode, and if escape sequence triggering device matches current transparent transmission device
    if (g_data_mode == QOSA_NULL || g_data_mode->dev_hd != dev_port)
    {
        QLOGV("non");
        return QOSA_AT_SIO_NON;
    }

    // Send exit transparent transmission mode event notification to AT center
    unir_examples_event_to_center(QAPP_EXAMPLES_DATA_MODE_ESCAPE, argv);

    // Do not actively exit transparent transmission logic here, exit transparent transmission mode at AT layer
    return QOSA_AT_SIO_NON;
}

/**
 * @brief DTR signal change handler function
 *
 * This function is called when DTR signal status changes. Executes corresponding processing logic based on DTR signal status.
 *
 * @param dev_port Device port type, identifying which device's DTR signal changed
 * @param dtr_status DTR signal status, 0 indicates low level, 1 indicates high level
 * @param argv Additional parameter pointer, used to pass extra data (not used in this function)
 * @return No return value
 */
static void unir_examples_dtr_changed_sig_handler(qosa_at_dev_type_e dev_port, qosa_bool_t dtr_status, void *argv)
{
    QOSA_UNUSED(argv);
    QOSA_UNUSED(dtr_status);
    QOSA_UNUSED(dev_port);

    /* When DTR signal is high level, exit transparent transmission, customers need to determine if dtr is supported in actual use */
    if (dtr_status == 1)
    {
        unir_examples_escape_sequence_handler(dev_port, argv);
    }
}

/**
 * @brief Exit data mode and switch to AT command mode
 *
 * This function is used to switch from data transmission mode back to AT command mode, release related resources and send OK response code
 */
static void unir_examples_data_mode_escape(void)
{
    /* Check if data mode status is valid */
    if (g_data_mode == QOSA_NULL)
    {
        /* Expired or invalid message */
        QLOGE("...");
        return;
    }

    /* Switch serial port mode from data transmission mode to AT command mode */
    qosa_at_sio_ex_change_mode(QOSA_AT_SIO_ATCMD_MODE, QOSA_NULL, QOSA_NULL, g_data_mode->dev_hd);

    /* watermark release */
    unir_examples_at_rx_tx_watermark_deinit(g_data_mode);

    /* Send AT command execution success response code */
    qosa_at_resp_basic_result_code(g_data_mode->dev_hd, QOSA_CMD_RC_OK);

    /* Release data mode structure memory and reset global pointer */
    qosa_free(g_data_mode);
    g_data_mode = QOSA_NULL;
}

/**
 * @brief Watermark low level callback function
 *
 * This callback function is triggered when memory watermark reaches low level.
 * Currently this function only prints a log message, specific low level processing logic can be added here in actual applications.
 *
 * @param wm_ptr Pointer to watermark structure
 * @param callback_data Callback function additional data pointer
 *
 * @return No return value
 */
static void unir_examples_rx_wm_low_level_cb(qosa_buffer_watermark_t *wm_ptr, void *callback_data)
{
    QOSA_UNUSED(wm_ptr);
    QOSA_UNUSED(callback_data);
    QLOGV("...");
}

/**
 * @brief High watermark callback function example
 *
 * This callback function is triggered when memory watermark reaches high level.
 * Currently this function only prints a log message, specific high level processing logic can be added here in actual applications.
 *
 * @param wm_ptr Pointer to watermark information structure
 * @param callback_data Callback function additional data pointer
 *
 * @return No return value
 */
static void unir_examples_rx_wm_high_level_cb(qosa_buffer_watermark_t *wm_ptr, void *callback_data)
{
    // Mark parameters as unused to avoid compiler warnings
    QOSA_UNUSED(wm_ptr);
    QOSA_UNUSED(callback_data);

    // Record high watermark event log
    QLOGV("...");
}

/**
 * @brief Watermark non-empty callback function
 *
 * This callback function is triggered when memory watermark status becomes non-empty.
 * Forward to task for further processing.
 *
 * @param wm_ptr Pointer to watermark structure (currently unused)
 * @param callback_data Callback data pointer, containing specific callback information
 */
static void unir_examples_rx_wm_non_empty_cb(qosa_buffer_watermark_t *wm_ptr, void *callback_data)
{
    // Mark parameters as unused to avoid compiler warnings
    QOSA_UNUSED(wm_ptr);
    QOSA_UNUSED(callback_data);

    QLOGV("...");
    // Forward callback data to center event handler function
    unir_examples_event_to_center(QAPP_EXAMPLES_FROM_SIO_DATA_CMD, callback_data);
}

/**
 * @brief Watermark low level callback function
 *
 * This callback function is triggered when memory watermark reaches low level.
 * When low level is reached, data can continue to be sent to serial port
 *
 * @param wm_ptr Pointer to watermark structure
 * @param callback_data Callback function additional data pointer
 *
 * @return No return value
 */
static void unir_examples_tx_wm_low_level_cb(qosa_buffer_watermark_t *wm_ptr, void *callback_data)
{
    QOSA_UNUSED(wm_ptr);
    QOSA_UNUSED(callback_data);
    QLOGV("...");
}

/**
 * @brief High watermark callback function
 *
 * This callback function is called when memory watermark reaches high level.
 * After reaching high level, need to stop sending data to serial port, need to wait for low event before continuing to send
 *
 * @param wm_ptr Pointer to watermark information structure
 * @param callback_data Callback function additional data pointer
 *
 * @return No return value
 */
static void unir_examples_tx_wm_high_level_cb(qosa_buffer_watermark_t *wm_ptr, void *callback_data)
{
    QOSA_UNUSED(wm_ptr);
    QOSA_UNUSED(callback_data);

    QLOGV("...");
}

/*===========================================================================
 * Function name: unir_examples_at_rx_tx_watermark_init
 * Function description: Initialize receive and transmit watermark related parameters in AT examples.
 *           Including initializing memory queues, setting high and low watermark thresholds, registering callback functions, etc.
 *
 * Parameter description:
 *   data_mode_ptr [in/out] - Pointer to unir_test_data_mode_t structure,
 *                            used to save RX/TX watermark related information and queue control parameters.
 *
 * Return value: None
 *
 * Important code block description:
 *   - Initialize RX watermark queue and clear existing data;
 *   - Set RX watermark counters and threshold values;
 *   - Register RX watermark related callback functions;
 *   - Perform same operations for TX watermark queue.
 *
 *=========================================================================*/
static void unir_examples_at_rx_tx_watermark_init(unir_test_data_mode_t *data_mode_ptr)
{
    /* Initialize receive watermark queue */
    qosa_buffer_queue_init(&data_mode_ptr->rx_wm_ptr, QAPP_AT_DEMO_WATERMARK_LIMIT, &data_mode_ptr->from_sio_q);
    if (QOSA_FALSE == qosa_buffer_is_wm_empty(&data_mode_ptr->rx_wm_ptr))
    {
        qosa_buffer_empty_queue(&data_mode_ptr->rx_wm_ptr);
    }

    /* Set receive watermark queue initial status and watermark thresholds */
    data_mode_ptr->rx_wm_ptr.current_bytes = 0;
    data_mode_ptr->rx_wm_ptr.low_watermark = QAPP_AT_DEMO_WATERMARK_LOW_LIMIT;
    data_mode_ptr->rx_wm_ptr.high_watermark = QAPP_AT_DEMO_WATERMARK_HIGH_LIMIT;

    /* Register receive watermark related callback functions */
    data_mode_ptr->rx_wm_ptr.wm_low_water_cb = unir_examples_rx_wm_low_level_cb;
    data_mode_ptr->rx_wm_ptr.wm_low_water_argv = (void *)data_mode_ptr;
    data_mode_ptr->rx_wm_ptr.wm_high_water_cb = unir_examples_rx_wm_high_level_cb;
    data_mode_ptr->rx_wm_ptr.wm_high_water_argv = (void *)data_mode_ptr;
    data_mode_ptr->rx_wm_ptr.wm_in_queue_cb = QOSA_NULL;
    data_mode_ptr->rx_wm_ptr.wm_become_empty_cb = QOSA_NULL;
    data_mode_ptr->rx_wm_ptr.wm_become_nonempty_cb = unir_examples_rx_wm_non_empty_cb;
    data_mode_ptr->rx_wm_ptr.wm_become_nonempty_argv = (void *)data_mode_ptr;

    /* Initialize transmit watermark queue */
    qosa_buffer_queue_init(&data_mode_ptr->tx_wm_ptr, QAPP_AT_DEMO_WATERMARK_LIMIT, &data_mode_ptr->to_sio_q);
    if (QOSA_FALSE == qosa_buffer_is_wm_empty(&data_mode_ptr->tx_wm_ptr))
    {
        qosa_buffer_empty_queue(&data_mode_ptr->tx_wm_ptr);
    }

    /* Set transmit watermark queue initial status and watermark thresholds */
    data_mode_ptr->tx_wm_ptr.current_bytes = 0;
    data_mode_ptr->tx_wm_ptr.low_watermark = QAPP_AT_DEMO_WATERMARK_LOW_LIMIT;
    data_mode_ptr->tx_wm_ptr.high_watermark = QAPP_AT_DEMO_WATERMARK_HIGH_LIMIT;

    /* Register transmit watermark related callback functions */
    data_mode_ptr->tx_wm_ptr.wm_low_water_cb = unir_examples_tx_wm_low_level_cb;
    data_mode_ptr->tx_wm_ptr.wm_low_water_argv = (void *)data_mode_ptr;
    data_mode_ptr->tx_wm_ptr.wm_high_water_cb = unir_examples_tx_wm_high_level_cb;
    data_mode_ptr->tx_wm_ptr.wm_high_water_argv = (void *)data_mode_ptr;
    /* These events, define according to your business needs */
    data_mode_ptr->tx_wm_ptr.wm_in_queue_cb = QOSA_NULL;
    data_mode_ptr->tx_wm_ptr.wm_become_empty_cb = QOSA_NULL;
    data_mode_ptr->tx_wm_ptr.wm_become_empty_argv = QOSA_NULL;
    data_mode_ptr->tx_wm_ptr.wm_become_nonempty_cb = QOSA_NULL;
    data_mode_ptr->tx_wm_ptr.wm_become_nonempty_argv = QOSA_NULL;
}

/**
 * @brief Release AT transceiver watermark related resources
 *
 * This function is used to clean up and release receive and transmit watermark resources used during AT data transmission,
 * including clearing queues, destroying queues, and releasing currently processing data packets.
 *
 * @param data_mode_ptr Pointer to test data mode structure, containing transceiver watermark related information
 */
static void unir_examples_at_rx_tx_watermark_deinit(unir_test_data_mode_t *data_mode_ptr)
{
    /* Release receive watermark queue resources */
    if (data_mode_ptr->rx_wm_ptr.q_ptr != QOSA_NULL)
    {
        /* If receive queue is not empty, first clear all data in queue */
        if (data_mode_ptr->rx_wm_ptr.current_bytes != 0)
        {
            qosa_buffer_empty_queue(&data_mode_ptr->rx_wm_ptr);
        }
        /* Destroy receive queue */
        qosa_buffer_queue_destroy(&data_mode_ptr->rx_wm_ptr);
    }

    /* Release currently processing receive data packet */
    if (data_mode_ptr->current_rx_ptr != QOSA_NULL)
    {
        qosa_buffer_free_packet(&data_mode_ptr->current_rx_ptr);
        data_mode_ptr->current_rx_ptr = QOSA_NULL;
    }

    /* Release transmit watermark queue resources */
    if (data_mode_ptr->tx_wm_ptr.q_ptr != QOSA_NULL)
    {
        /* If transmit queue is not empty, first clear all data in queue */
        if (data_mode_ptr->tx_wm_ptr.current_bytes != 0)
        {
            qosa_buffer_empty_queue(&data_mode_ptr->tx_wm_ptr);
        }
        /* Destroy transmit queue */
        qosa_buffer_queue_destroy(&data_mode_ptr->tx_wm_ptr);
    }

    /* Release currently processing transmit data packet */
    if (data_mode_ptr->current_tx_ptr != QOSA_NULL)
    {
        qosa_buffer_free_packet(&data_mode_ptr->current_tx_ptr);
        data_mode_ptr->current_tx_ptr = QOSA_NULL;
    }
}

/**
 * @brief Enter transparent data mode processing function
 *
 * This function is used to switch from AT command mode to transparent data transmission mode, mainly completing memory allocation,
 * mode initialization, callback function registration, and mode switching operations.
 *
 * @param cmd AT command structure pointer, containing device port and other information
 *
 * @return qosa_common_error_e Error code
 *         - QOSA_OK: Successfully entered raw data mode
 *         - QOSA_ERROR_NO_MEMORY: Memory allocation failed
 */
static qosa_common_error_e unir_examples_raw_enter(qosa_at_cmd_t *cmd)
{
    unir_test_data_mode_t *data_mode_ptr = QOSA_NULL;

    QLOGV("...");

    /* Allocate data structure memory required for raw data mode */
    data_mode_ptr = (unir_test_data_mode_t *)qosa_malloc(sizeof(unir_test_data_mode_t));
    if (data_mode_ptr == QOSA_NULL)
    {
        return QOSA_ERROR_NO_MEMORY;
    }
    qosa_memset(data_mode_ptr, 0, sizeof(unir_test_data_mode_t));
    data_mode_ptr->dev_hd = cmd->dev_port;
    // Initialize watermark related resources, used for receiving or transmitting data
    unir_examples_at_rx_tx_watermark_init(data_mode_ptr);
    g_data_mode = data_mode_ptr;

    /* Register serial port IO callback function */
    qosa_at_sio_register_callback_func(&unir_examples_sio_func_tabl, data_mode_ptr->dev_hd);
    /* Finish current AT command response */
    qosa_at_resp_finish(data_mode_ptr->dev_hd);
    /* Switch to raw data transmission mode */
    qosa_at_sio_ex_change_mode(QOSA_AT_SIO_RAW_DATA_MODE, &data_mode_ptr->rx_wm_ptr, &data_mode_ptr->tx_wm_ptr, data_mode_ptr->dev_hd);
    /* Send CONNECT result code, notify upper layer that data mode has been entered */
    qosa_at_resp_basic_result_code(data_mode_ptr->dev_hd, QOSA_CMD_RC_CONNECT);
    return QOSA_OK;
}

/**
 * @brief Process AT command qexampleraw execution function
 * @param cmd Pointer to AT command structure, containing command type, device port and other information
 * @return No return value
 */
void unir_exec_example_qexampleraw_cmd(qosa_at_cmd_t *cmd)
{
    qosa_common_error_e ret = QOSA_OK;

    // Execute different operations based on command type
    switch (cmd->type)
    {
        case QOSA_AT_CMD_TEST: {
            // Process AT command test request, return command supported parameter format
            qosa_at_resp_cmd(cmd->dev_port, QOSA_ATCI_RESULT_CODE_OK, QOSA_CMD_RC_OK, QOSA_NULL, 1);
        }
        break;
        case QOSA_AT_CMD_EXE: {
            // Execute AT command, enter transparent transmission mode
            ret = unir_examples_raw_enter(cmd);
            if (ret != QOSA_OK)
            {
                // Failed to enter transparent transmission mode, return parameter error
                qosa_at_resp_cme_error(cmd->dev_port, QOSA_ERR_AT_CME_PARAM_INVALID);
            }
        }
        break;
        default:
            // Unsupported command type, return operation not supported error
            QOSA_RETURN_CME_ERR(cmd->dev_port, QOSA_ERR_AT_CME_OPERATION_NOT_SUPPORTED);
            break;
    }
}

/**
 * @brief Receive serial port data processing function
 *
 * This function is used to process received serial port data, obtain data from cache and process it,
 * count written data amount, and release processed data buffers.
 *
 * @param argv Pointer to unir_test_data_mode_t structure, containing data processing related information
 *             including receive window manager pointer (rx_wm_ptr) and current receive data pointer (current_rx_ptr)
 */
static void unir_examples_recv_sio_data(void *argv)
{
    QOSA_UNUSED(argv);

    unir_test_data_mode_t *data_mode_ptr = QOSA_NULL;
    qosa_uint32_t          cache_cnt = 0;
    qosa_uint32_t          write_count = 0;

    /* Parameter validity check */
    if (argv == QOSA_NULL)
    {
        return;
    }
    data_mode_ptr = (unir_test_data_mode_t *)argv;

    /* Get data from cache */
    cache_cnt = qosa_buffer_queue_cnt(&data_mode_ptr->rx_wm_ptr);
    QLOGV("cache count is %d", cache_cnt);

    /* Check if cache and current receive data are empty */
    if (cache_cnt <= 0 && qosa_buffer_length_packet(data_mode_ptr->current_rx_ptr) <= 0)
    {
        return;
    }

    /* Loop process all data packets in receive data queue */
    while (data_mode_ptr->current_rx_ptr != QOSA_NULL || (data_mode_ptr->current_rx_ptr = qosa_buffer_dequeue(&data_mode_ptr->rx_wm_ptr)) != QOSA_NULL)
    {
        // Here is just printing received data for demonstration, users need to save and process received data themselves
        QLOGV("recv:[%s]", data_mode_ptr->current_rx_ptr->data_ptr);
        /* Accumulate used data amount */
        write_count += data_mode_ptr->current_rx_ptr->used;
        /* Release processed data buffer */
        data_mode_ptr->current_rx_ptr = qosa_buffer_free_block(data_mode_ptr->current_rx_ptr);
    }
}

/**
 * @brief Initialize AT example function
 *
 * This function is used to initialize AT example related resources, including registering AT command processing callback functions,
 * creating message queues and creating AT event processing tasks. Ensure AT function can run normally.
 *
 * @param None
 * @return None
 */
void unir_at_cmd_demo_init(void)
{
    // Register cb processing function in AT thread, put all output into AT thread for management
    qosa_center_set_cmd_handler(QOSA_CENTER_EVENT_APPS_USE_RESERVER0_CMD, unir_examples_at_result_handler);
}
