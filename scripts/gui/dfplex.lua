-- DFPlex multiplayer window: host this fortress (players, kicking, who may pause) or join
-- someone else's game, without the console. Open it with Ctrl-Shift-M, or gui/dfplex.
--@ module = true

local gui = require('gui')
local json = require('json')
local widgets = require('gui.widgets')

local function query()
    local ok, v = pcall(json.decode, dfhack.run_command_silent('dfplex', 'info'))
    if not ok or type(v) ~= 'table' then
        return {host={hosting=false}, client={joined=false}, map_loaded=false}
    end
    return v
end

-- The join fields start from the last game joined successfully (saved by dfplex itself in
-- dfhack-config/dfplex.json), or this machine as "player" with no password.
local function join_defaults(state)
    local last = state.last_join or {}
    local function pick(v, default) return (type(v) == 'string' and v ~= '') and v or default end
    return {
        address=pick(last.address, 'localhost'),
        name=pick(last.name, 'player'),
        password=type(last.password) == 'string' and last.password or '',
    }
end

-- An EditField that shows its text as asterisks unless reveal() says otherwise.
PasswordField = defclass(PasswordField, widgets.EditField)
PasswordField.ATTRS{
    reveal=DEFAULT_NIL,
}

function PasswordField:render(dc)
    PasswordField.super.render(self, dc)
    if self.reveal and self.reveal() then return end
    local body = self.text_area.frame_body
    local n = body and math.min(#self.text, body.width) or 0
    if n > 0 then
        dfhack.screen.paintString({fg=COLOR_LIGHTCYAN, bg=COLOR_BLACK}, body.x1, body.y1, ('*'):rep(n))
    end
end

local PAUSE_OPTIONS = {
    {label='anyone', value='anyone'},
    {label='only the host', value='host'},
    {label='all who paused must resume', value='consensus'},
}

DfplexWindow = defclass(DfplexWindow, widgets.Window)
DfplexWindow.ATTRS{
    frame_title='DFPlex multiplayer',
    frame={w=66, h=34},
    resizable=true,
    resize_min={w=56, h=30},
}

function DfplexWindow:init()
    self.state = query()
    local saved = join_defaults(self.state)
    self.show_password = false
    self.next_refresh = 0
    local function hosting() return self.state.host.hosting end
    local function joined() return self.state.client.joined end

    self:addviews{
        widgets.Label{frame={t=0, l=0}, text={{text='Host this fortress', pen=COLOR_YELLOW}}},
        widgets.Label{frame={t=1, l=2}, text={{text=self:callback('host_status')}}},
        widgets.HotkeyLabel{
            frame={t=2, l=2},
            key='CUSTOM_H',
            label=function() return hosting() and 'Stop hosting' or 'Start hosting' end,
            auto_width=true,
            on_activate=self:callback('toggle_host'),
            visible=function() return not joined() end,
        },
        widgets.CycleHotkeyLabel{
            view_id='pause',
            frame={t=3, l=2},
            key='CUSTOM_P',
            label='Who may pause and resume:',
            options=PAUSE_OPTIONS,
            on_change=function(value) dfhack.run_command_silent('dfplex', 'pause', value) end,
            visible=hosting,
        },
        widgets.Label{frame={t=5, l=2}, text='Players:', visible=hosting},
        widgets.List{
            view_id='players',
            frame={t=6, l=4, h=7},
            visible=hosting,
        },
        widgets.HotkeyLabel{
            frame={t=13, l=2},
            key='CUSTOM_K',
            label='Kick the selected player',
            auto_width=true,
            on_activate=self:callback('kick'),
            visible=hosting,
            enabled=function()
                local _, choice = self.subviews.players:getSelected()
                return choice and choice.id ~= nil
            end,
        },

        widgets.Label{frame={t=15, l=0}, text={{text='Join a game', pen=COLOR_YELLOW}}},
        widgets.Label{frame={t=16, l=2}, text={{text=self:callback('client_status')}}},
        widgets.EditField{
            view_id='address',
            frame={t=17, l=2},
            key='CUSTOM_A',
            label_text='Host address: ',
            on_submit=self:callback('join'),
            text=saved.address or '',
            visible=function() return not joined() and not hosting() end,
        },
        widgets.EditField{
            view_id='name',
            frame={t=18, l=2},
            key='CUSTOM_N',
            label_text='Your name:    ',
            on_submit=self:callback('join'),
            text=saved.name or '',
            visible=function() return not joined() and not hosting() end,
        },
        PasswordField{
            view_id='password',
            frame={t=19, l=2},
            key='CUSTOM_W',
            label_text='Password:     ',
            on_submit=self:callback('join'),
            text=saved.password or '',
            reveal=function() return self.show_password end,
            visible=function() return not joined() and not hosting() end,
        },
        widgets.ToggleHotkeyLabel{
            frame={t=20, l=2},
            key='CUSTOM_S',
            label='Show password',
            initial_option=false,
            on_change=function(on) self.show_password = on end,
            visible=function() return not joined() and not hosting() end,
        },
        widgets.HotkeyLabel{
            frame={t=21, l=2},
            key='CUSTOM_J',
            label='Join',
            auto_width=true,
            on_activate=self:callback('join'),
            visible=function() return not joined() and not hosting() end,
        },
        widgets.HotkeyLabel{
            frame={t=17, l=2},
            key='CUSTOM_L',
            label='Leave the game',
            auto_width=true,
            on_activate=self:callback('leave'),
            visible=joined,
        },

        widgets.WrappedLabel{
            frame={t=23, l=0, r=0},
            text_to_wrap='While playing: Ctrl-T to chat (/help lists commands such as /follow and ' ..
                '/goto), Ctrl-X to mark a spot for everyone. Players leave with Esc, then Enter. ' ..
                'Host settings (port, password, max players, rejoin time) are in ' ..
                'dfhack-config/dfplex.json, which also remembers the last game you joined.',
            text_pen=COLOR_GREY,
        },
    }
    self:refresh()
end

function DfplexWindow:host_status()
    local h = self.state.host
    if not h.hosting then
        if self.state.client.joined then return 'You are playing in someone else\'s game.' end
        return 'Not hosting.'
    end
    local s = ('Hosting as %s on port %d, %s, up to %d players.'):format(h.name or 'host', h.port or 0,
        h.password_set and 'password set' or 'NO password', h.max_players or 0)
    return s
end

function DfplexWindow:client_status()
    local c = self.state.client
    if c.joined then return c.status or 'Joined.' end
    if self.state.host.hosting then return 'Stop hosting to join someone else\'s game.' end
    return 'Address: a name or IP address, :PORT if not 8765.'
end

function DfplexWindow:refresh()
    self.state = query()
    local h = self.state.host
    local choices = {}
    for _, p in ipairs(h.players or {}) do
        local view = (p.view or ''):gsub('^dwarfmode/', '')
        if view == 'Default' then view = 'on the map' end
        table.insert(choices, {
            text=('#%d %s  %s  (%s)'):format(p.id, p.name, p.address or '', view),
            id=p.id,
        })
    end
    for _, n in ipairs(h.kept or {}) do
        table.insert(choices, {text=('%s  (left; their place is kept)'):format(n)})
    end
    if #choices == 0 then
        table.insert(choices, {text='Nobody yet. Players join with gui/dfplex or dfplex join.'})
    end
    local list = self.subviews.players
    local sel = list:getSelected()
    list:setChoices(choices, math.min(sel or 1, #choices))
    if h.pause then self.subviews.pause:setOption(h.pause) end
end

function DfplexWindow:onRenderFrame(dc, rect)
    DfplexWindow.super.onRenderFrame(self, dc, rect)
    local now = dfhack.getTickCount()
    if now >= self.next_refresh then
        self.next_refresh = now + 1000
        self:refresh()
    end
end

function DfplexWindow:toggle_host()
    if self.state.host.hosting then
        dfhack.run_command('dfplex', 'host', 'stop')
    else
        dfhack.run_command('dfplex', 'host')
    end
    self:refresh()
end

function DfplexWindow:kick()
    local _, choice = self.subviews.players:getSelected()
    if choice and choice.id then
        dfhack.run_command('dfplex', 'kick', '#' .. choice.id)
        self:refresh()
    end
end

function DfplexWindow:join()
    local address = self.subviews.address.text:match('^%s*(.-)%s*$')
    local name = self.subviews.name.text:match('^%s*(.-)%s*$')
    local password = self.subviews.password.text
    if address == '' or name == '' then
        dfhack.printerr('dfplex: fill in the host address and your name')
        return
    end
    -- dfplex saves these as the defaults once the host lets us in
    local screen = self.parent_view
    screen:dismiss()
    if password ~= '' then
        dfhack.run_command('dfplex', 'join', address, name, password)
    else
        dfhack.run_command('dfplex', 'join', address, name)
    end
end

function DfplexWindow:leave()
    local screen = self.parent_view
    screen:dismiss()
    dfhack.run_command('dfplex', 'leave')
end

DfplexScreen = defclass(DfplexScreen, gui.ZScreen)
DfplexScreen.ATTRS{
    focus_path='dfplex',
}

function DfplexScreen:init()
    self:addviews{DfplexWindow{}}
end

function DfplexScreen:onDismiss()
    view = nil
end

if dfhack_flags.module then
    return
end

view = view and view:raise() or DfplexScreen{}:show()
