/*****************************************************************/ /**
* @file at_demo_def.h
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
* <tr><td>2024-09-02 <td>1.0 <td>Larson.Li <td> Init
* </table>
**********************************************************************/
#ifndef __AT_DEMO_DEF_H__
#define __AT_DEMO_DEF_H__

#include "qosa_def.h"
#include "qosa_sys.h"
#include "qosa_at_param.h"
#include "at_demo_cmd.h"

/*===========================================================================
 *  Macro Definition
 ===========================================================================*/

qosa_at_desc_t unir_examples_at_desc[] = {

    {"+qexampleedit", unir_exec_example_qexampleedit_cmd, 0},
    {"+qexamplehello", unir_exec_example_qexamplehello_cmd, 0},
    {"+qexampleraw", unir_exec_example_qexampleraw_cmd, 0},
    {QOSA_NULL, QOSA_NULL, 0}};

/*===========================================================================
  *  Enum
  ===========================================================================*/

void unir_at_cmd_demo_init(void);

#endif /* __AT_DEMO_DEF_H__ */
