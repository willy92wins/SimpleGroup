// ============================================================================
// LFPG_MemberRowView.c - 4_World/ui
// One member row in the group panel. Dabs ScriptView plus ViewController.
//
// Layout bindings:
//  - LeaderTag: localized "Leader" on the leader row, "Admin" on an admin row,
//    empty otherwise
//  - MemberName: player name, with the localized "(you)" on the local row
//  - BtnTransfer: visible to the leader, hidden on the leader's own row
//  - BtnAdmin: visible to the leader on every non-leader row
//  - BtnKick: visible to the leader and to an admin on every row but their own
//    and the leader's
//
// An offline name is grey. The row has no online dot.
// ============================================================================

class LFPG_MemberRowController extends ViewController
{
    // Bound properties (nombres deben coincidir con Binding_Name del layout)
    string LeaderTag;
    string MemberName;

    static const int BTN_IDLE = ARGB(0, 0, 0, 0);
    static const int BTN_HOT = ARGB(255, 255, 0, 0);

    // Datos internos (no bindeados)
    string m_MemberUID;
    bool m_IsLeader;
    bool m_IsAdmin;
    bool m_IsSelf;
    bool m_IsOnline;
    bool m_LocalIsLeader;
    bool m_LocalIsAdmin;

    // Second click must arrive before this mission time (ms). 0 means not armed.
    protected int m_KickConfirmUntil;
    protected int m_TransferConfirmUntil;
    protected int m_AdminConfirmUntil;
    protected bool m_TransferHover;
    protected bool m_KickHover;
    protected bool m_AdminHover;

    // Buttons (loaded by LoadWidgetsAsVariables)
    ButtonWidget BtnTransfer;
    ButtonWidget BtnAdmin;
    ButtonWidget BtnKick;

    void LFPG_MemberRowController()
    {
        LeaderTag = "";
        MemberName = "";
        m_MemberUID = "";
        m_IsLeader = false;
        m_IsAdmin = false;
        m_IsSelf = false;
        m_IsOnline = false;
        m_LocalIsLeader = false;
        m_LocalIsAdmin = false;
        m_KickConfirmUntil = 0;
        m_TransferConfirmUntil = 0;
        m_AdminConfirmUntil = 0;
        m_TransferHover = false;
        m_KickHover = false;
        m_AdminHover = false;
    }

    void SetData(string uid, string name, bool isLeader, bool isAdmin, bool isLocalPlayer, bool localIsLeader, bool localIsAdmin, bool isOnline)
    {
        bool sameMember = false;
        if (m_MemberUID == uid)
        {
            sameMember = true;
        }

        bool sameIdentifiedMember = false;
        if (sameMember && m_MemberUID != "")
        {
            sameIdentifiedMember = true;
        }

        string prevLeaderTag = LeaderTag;
        string prevMemberName = MemberName;
        bool prevIsAdmin = m_IsAdmin;
        bool prevLocalIsLeader = m_LocalIsLeader;
        bool prevLocalIsAdmin = m_LocalIsAdmin;

        m_MemberUID = uid;
        m_IsLeader = isLeader;
        m_IsAdmin = isAdmin;
        m_IsSelf = isLocalPlayer;
        m_LocalIsLeader = localIsLeader;
        m_LocalIsAdmin = localIsAdmin;

        if (isLeader)
        {
            LeaderTag = Widget.TranslateString("#STR_LFPG_UI_LEADER");
        }
        else if (isAdmin && !localIsLeader)
        {
            // The leader sees the admin rank on the "Remove admin" button of that row;
            // the tag would sit under the row's buttons (group_member_row.layout:42-161).
            LeaderTag = Widget.TranslateString("#STR_LFPG_UI_ADMIN");
        }
        else
        {
            LeaderTag = "";
        }

        MemberName = name;
        if (isLocalPlayer)
        {
            string youTag = Widget.TranslateString("#STR_LFPG_UI_YOU");
            MemberName = MemberName + " ";
            MemberName = MemberName + youTag;
        }

        if (!sameIdentifiedMember || LeaderTag != prevLeaderTag)
        {
            string propStar = "LeaderTag";
            NotifyPropertyChanged(propStar);
        }

        if (!sameIdentifiedMember || MemberName != prevMemberName)
        {
            string propName = "MemberName";
            NotifyPropertyChanged(propName);
        }

        // Botones visibles segun el rango local y las reglas del encargo.
        bool showTransfer = false;
        if (localIsLeader && !isLocalPlayer)
        {
            showTransfer = true;
        }
        bool showAdmin = false;
        if (localIsLeader && !isLocalPlayer && !isLeader)
        {
            showAdmin = true;
        }
        bool showKick = false;
        if (!isLocalPlayer && !isLeader && (localIsLeader || localIsAdmin))
        {
            showKick = true;
        }
        bool showButtons = showTransfer || showAdmin || showKick;

        if (BtnTransfer)
        {
            BtnTransfer.Show(showTransfer);
        }
        if (BtnAdmin)
        {
            BtnAdmin.Show(showAdmin);
        }
        if (BtnKick)
        {
            BtnKick.Show(showKick);
        }

        if (m_LayoutRoot)
        {
            Widget rankTag = m_LayoutRoot.FindAnyWidget("LeaderTagText");
            if (rankTag)
            {
                if (showKick)
                    rankTag.SetPos(212.0, 0.0);
                else
                    rankTag.SetPos(268.0, 0.0);
            }
            string nameClipName = "MemberNameClip";
            Widget nameClip = m_LayoutRoot.FindAnyWidget(nameClipName);
            string nameTextName = "MemberNameText";
            TextWidget nameText = TextWidget.Cast(m_LayoutRoot.FindAnyWidget(nameTextName));
            if (nameText)
            {
                if (showTransfer || showAdmin)
                {
                    nameText.SetSize(86.0, 34.0);
                    if (nameClip)
                        nameClip.SetSize(86.0, 34.0);
                }
                else if (showKick)
                {
                    // An admin sees only Kick: the "Admin" tag goes left of it.
                    nameText.SetSize(196.0, 34.0);
                    if (nameClip)
                        nameClip.SetSize(196.0, 34.0);
                }
                else
                {
                    nameText.SetSize(250.0, 34.0);
                    if (nameClip)
                        nameClip.SetSize(250.0, 34.0);
                }
            }
        }

        m_IsOnline = isOnline;

        // A recycled row or a hidden action must not keep a pending confirm.
        // A rank or local-role change also cancels armed confirms: a pending
        // "Remove admin" must not turn into GRANT_ADMIN after a sync changes
        // m_IsAdmin.
        bool resetActions = !sameMember;
        if (m_IsAdmin != prevIsAdmin)
            resetActions = true;
        if (m_LocalIsLeader != prevLocalIsLeader)
            resetActions = true;
        if (m_LocalIsAdmin != prevLocalIsAdmin)
            resetActions = true;
        if (!showButtons)
        {
            if (m_KickConfirmUntil > 0 || m_TransferConfirmUntil > 0 || m_AdminConfirmUntil > 0 || m_KickHover || m_TransferHover || m_AdminHover)
                resetActions = true;
            m_KickHover = false;
            m_TransferHover = false;
            m_AdminHover = false;
        }
        if (!showAdmin)
        {
            if (m_AdminConfirmUntil > 0 || m_AdminHover)
                resetActions = true;
            m_AdminConfirmUntil = 0;
            m_AdminHover = false;
        }
        if (resetActions)
        {
            m_KickConfirmUntil = 0;
            m_TransferConfirmUntil = 0;
            m_AdminConfirmUntil = 0;
            SetCaption("BtnKickLabel", "#STR_LFPG_UI_KICK");
            SetCaption("BtnTransferLabel", "#STR_LFPG_UI_TRANSFER");
            SetAdminCaption();
            PaintRowButtons();
        }
        else
        {
            SetAdminCaption();
        }
    }

    protected void SetAdminCaption()
    {
        if (m_AdminConfirmUntil > 0)
        {
            SetCaption("BtnAdminLabel", "#STR_LFPG_UI_CONFIRM_KICK");
        }
        else if (m_IsAdmin)
        {
            SetCaption("BtnAdminLabel", "#STR_LFPG_UI_REMOVE_ADMIN");
        }
        else
        {
            SetCaption("BtnAdminLabel", "#STR_LFPG_UI_MAKE_ADMIN");
        }
    }

    // Hot while that button's confirm is armed or the pointer is over it.
    protected void PaintRowButtons()
    {
        if (!m_LayoutRoot)
            return;

        string transferPanelName = "BtnTransferPanel";
        Widget transferPanel = m_LayoutRoot.FindAnyWidget(transferPanelName);
        if (transferPanel)
        {
            bool transferHot = false;
            if (m_TransferConfirmUntil > 0)
            {
                transferHot = true;
            }
            if (m_TransferHover)
            {
                transferHot = true;
            }
            if (transferHot)
            {
                transferPanel.SetColor(BTN_HOT);
            }
            else
            {
                transferPanel.SetColor(BTN_IDLE);
            }
        }

        string kickPanelName = "BtnKickPanel";
        Widget kickPanel = m_LayoutRoot.FindAnyWidget(kickPanelName);
        if (kickPanel)
        {
            bool kickHot = false;
            if (m_KickConfirmUntil > 0)
            {
                kickHot = true;
            }
            if (m_KickHover)
            {
                kickHot = true;
            }
            if (kickHot)
            {
                kickPanel.SetColor(BTN_HOT);
            }
            else
            {
                kickPanel.SetColor(BTN_IDLE);
            }
        }

        string adminPanelName = "BtnAdminPanel";
        Widget adminPanel = m_LayoutRoot.FindAnyWidget(adminPanelName);
        if (adminPanel)
        {
            bool adminHot = false;
            if (m_AdminConfirmUntil > 0)
            {
                adminHot = true;
            }
            if (m_AdminHover)
            {
                adminHot = true;
            }
            if (adminHot)
            {
                adminPanel.SetColor(BTN_HOT);
            }
            else
            {
                adminPanel.SetColor(BTN_IDLE);
            }
        }
    }

    override bool OnMouseEnter(Widget w, int x, int y)
    {
        if (!w)
            return false;

        string enteredName = w.GetName();
        if (enteredName == "BtnTransfer")
        {
            m_TransferHover = true;
            PaintRowButtons();
        }
        else if (enteredName == "BtnAdmin")
        {
            m_AdminHover = true;
            PaintRowButtons();
        }
        else if (enteredName == "BtnKick")
        {
            m_KickHover = true;
            PaintRowButtons();
        }
        return false;
    }

    override bool OnMouseLeave(Widget w, Widget enterW, int x, int y)
    {
        if (!w)
            return false;

        string leftName = w.GetName();
        if (leftName == "BtnTransfer")
        {
            m_TransferHover = false;
            PaintRowButtons();
        }
        else if (leftName == "BtnAdmin")
        {
            m_AdminHover = false;
            PaintRowButtons();
        }
        else if (leftName == "BtnKick")
        {
            m_KickHover = false;
            PaintRowButtons();
        }
        return false;
    }

    protected void SetCaption(string widgetName, string stringId)
    {
        if (!m_LayoutRoot)
            return;

        TextWidget caption = TextWidget.Cast(m_LayoutRoot.FindAnyWidget(widgetName));
        if (!caption)
            return;

        string shown = Widget.TranslateString(stringId);
        caption.SetText(shown);
    }

    // Relay_Command: transferir liderazgo. Second click within 3s sends the RPC.
    bool OnTransferExecute(ButtonCommandArgs args)
    {
        if (m_MemberUID == "")
            return false;
        if (!GetGame())
            return false;

        int nowTransfer = GetGame().GetTime();
        bool transferArmed = false;
        if (m_TransferConfirmUntil > 0)
        {
            if (nowTransfer <= m_TransferConfirmUntil)
            {
                transferArmed = true;
            }
        }
        if (!transferArmed)
        {
            // Both prompts say "Confirm?". Switching action cancels the other.
            if (m_KickConfirmUntil > 0)
            {
                m_KickConfirmUntil = 0;
                SetCaption("BtnKickLabel", "#STR_LFPG_UI_KICK");
            }
            if (m_AdminConfirmUntil > 0)
            {
                m_AdminConfirmUntil = 0;
                SetAdminCaption();
            }
            m_TransferConfirmUntil = nowTransfer + 3000;
            SetCaption("BtnTransferLabel", "#STR_LFPG_UI_CONFIRM_TRANSFER");
            PaintRowButtons();
            return true;
        }

        m_TransferConfirmUntil = 0;
        SetCaption("BtnTransferLabel", "#STR_LFPG_UI_TRANSFER");
        PaintRowButtons();
        SendMemberRPC(LFPG_RPC_C2S_REQUEST_TRANSFER, m_MemberUID);
        return true;
    }

    // Called from the open panel tick. Restores the label after the window.
    void ExpireConfirm(int nowMs)
    {
        if (m_KickConfirmUntil > 0)
        {
            if (nowMs > m_KickConfirmUntil)
            {
                m_KickConfirmUntil = 0;
                SetCaption("BtnKickLabel", "#STR_LFPG_UI_KICK");
                PaintRowButtons();
            }
        }
        if (m_TransferConfirmUntil > 0)
        {
            if (nowMs > m_TransferConfirmUntil)
            {
                m_TransferConfirmUntil = 0;
                SetCaption("BtnTransferLabel", "#STR_LFPG_UI_TRANSFER");
                PaintRowButtons();
            }
        }
        if (m_AdminConfirmUntil > 0)
        {
            if (nowMs > m_AdminConfirmUntil)
            {
                m_AdminConfirmUntil = 0;
                SetAdminCaption();
                PaintRowButtons();
            }
        }
    }

    // Relay_Command: dar o quitar admin. Second click within 3s sends the RPC.
    bool OnAdminExecute(ButtonCommandArgs args)
    {
        if (m_MemberUID == "")
            return false;
        if (!GetGame())
            return false;
        if (!m_LocalIsLeader || m_IsLeader || m_IsSelf)
            return false;

        int nowAdmin = GetGame().GetTime();
        bool adminArmed = false;
        if (m_AdminConfirmUntil > 0)
        {
            if (nowAdmin <= m_AdminConfirmUntil)
            {
                adminArmed = true;
            }
        }
        if (!adminArmed)
        {
            if (m_KickConfirmUntil > 0)
            {
                m_KickConfirmUntil = 0;
                SetCaption("BtnKickLabel", "#STR_LFPG_UI_KICK");
            }
            if (m_TransferConfirmUntil > 0)
            {
                m_TransferConfirmUntil = 0;
                SetCaption("BtnTransferLabel", "#STR_LFPG_UI_TRANSFER");
            }
            m_AdminConfirmUntil = nowAdmin + 3000;
            SetAdminCaption();
            PaintRowButtons();
            return true;
        }

        m_AdminConfirmUntil = 0;
        SetAdminCaption();
        PaintRowButtons();
        int rpcType = LFPG_RPC_C2S_GRANT_ADMIN;
        if (m_IsAdmin)
            rpcType = LFPG_RPC_C2S_REVOKE_ADMIN;
        SendMemberRPC(rpcType, m_MemberUID);
        return true;
    }

    // Relay_Command: expulsar. Second click within 3s sends the RPC.
    bool OnKickExecute(ButtonCommandArgs args)
    {
        if (m_MemberUID == "")
            return false;
        if (!GetGame())
            return false;

        int nowKick = GetGame().GetTime();
        bool kickArmed = false;
        if (m_KickConfirmUntil > 0)
        {
            if (nowKick <= m_KickConfirmUntil)
            {
                kickArmed = true;
            }
        }
        if (!kickArmed)
        {
            // Both prompts say "Confirm?". Switching action cancels the other.
            if (m_TransferConfirmUntil > 0)
            {
                m_TransferConfirmUntil = 0;
                SetCaption("BtnTransferLabel", "#STR_LFPG_UI_TRANSFER");
            }
            if (m_AdminConfirmUntil > 0)
            {
                m_AdminConfirmUntil = 0;
                SetAdminCaption();
            }
            m_KickConfirmUntil = nowKick + 3000;
            SetCaption("BtnKickLabel", "#STR_LFPG_UI_CONFIRM_KICK");
            PaintRowButtons();
            return true;
        }

        m_KickConfirmUntil = 0;
        SetCaption("BtnKickLabel", "#STR_LFPG_UI_KICK");
        PaintRowButtons();
        SendMemberRPC(LFPG_RPC_C2S_REQUEST_KICK, m_MemberUID);
        return true;
    }

    // Envia via PlayerBase (funciona desde cualquier distancia)
    protected void SendMemberRPC(int rpcType, string targetUID)
    {
        PlayerBase player = PlayerBase.Cast(GetGame().GetPlayer());
        if (!player)
            return;

        ScriptRPC rpc = new ScriptRPC();
        rpc.Write(targetUID);
        rpc.Send(player, rpcType, true, null);
    }
};

// ============================================================================
// LFPG_MemberRowView - ScriptView wrapper
// ============================================================================
class LFPG_MemberRowView extends ScriptView
{
    static const int NAME_ONLINE = ARGB(255, 255, 255, 255);
    static const int NAME_OFFLINE = ARGB(255, 118, 118, 118);
    override string GetLayoutFile()
    {
        return "SimpleGroup/gui/layouts/group_member_row.layout";
    }

    override typename GetControllerType()
    {
        return LFPG_MemberRowController;
    }

    override bool UseUpdateLoop()
    {
        return false;
    }

    LFPG_MemberRowController GetRowController()
    {
        return LFPG_MemberRowController.Cast(GetController());
    }

    // Panel tick. The controller owns the confirm window.
    void ExpireConfirm(int nowMs)
    {
        LFPG_MemberRowController rowCtrl = GetRowController();
        if (rowCtrl)
        {
            rowCtrl.ExpireConfirm(nowMs);
        }
    }

    void SetMemberData(string uid, string name, bool isLeader, bool isAdmin, bool isLocalPlayer, bool localIsLeader, bool localIsAdmin, bool isOnline)
    {
        LFPG_MemberRowController ctrl = GetRowController();
        if (ctrl)
        {
            ctrl.SetData(uid, name, isLeader, isAdmin, isLocalPlayer, localIsLeader, localIsAdmin, isOnline);
        }

        ApplyOnlineLook(isOnline);
    }

    // FIX I-20: Update in-place (mismo row reciclado, evita recrear widgets)
    void UpdateMemberData(string uid, string name, bool isLeader, bool isAdmin, bool isLocalPlayer, bool localIsLeader, bool localIsAdmin, bool isOnline)
    {
        LFPG_MemberRowController ctrl = GetRowController();
        if (ctrl)
        {
            ctrl.SetData(uid, name, isLeader, isAdmin, isLocalPlayer, localIsLeader, localIsAdmin, isOnline);
        }
        ApplyOnlineLook(isOnline);
    }

    // Name colour only. Offline names are grey.
    protected void ApplyOnlineLook(bool isOnline)
    {
        Widget root = GetLayoutRoot();
        if (!root)
            return;

        string nameTextName = "MemberNameText";
        TextWidget nameText = TextWidget.Cast(root.FindAnyWidget(nameTextName));
        if (!nameText)
            return;

        if (isOnline)
        {
            nameText.SetColor(NAME_ONLINE);
        }
        else
        {
            nameText.SetColor(NAME_OFFLINE);
        }
    }
};
