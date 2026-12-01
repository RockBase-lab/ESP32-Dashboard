# Claude Code — project context


<!-- cloude-code-toolbox:mcp-skills-awareness-begin -->

### MCP & Skills awareness (Claude Code ToolBox)

_Last synced: 2026-11-28T22:56:28.176Z._

- **Full report:** `.claude/cloude-code-toolbox-mcp-skills-awareness.md` in this workspace (auto-overwritten on each scan). Use it as ground truth for configured servers and skill folders.
- **MCP:** For **live tools** in Claude Code, enable the matching server via `/mcp`. Servers are configured in `~/.claude.json` (user) and `.mcp.json` (project).
- **When the user’s task matches a server** (e.g. Confluence work and a **Confluence** / **Atlassian** MCP is listed), **prefer that server id** and plan on tool use—not only file search.
- **Skills:** Folders below contain `SKILL.md`; attach or cite paths in chat when relevant.

#### Workspace MCP

- `/Users/mgresham/Documents/nm-epd-420/ESP32-Dashboard/.mcp.json` _(workspace: ESP32-Dashboard)_ — _file missing_

_No active workspace servers in mcp.json._

#### User MCP

- `/Users/mgresham/.claude.json` — _no servers defined_

_No active user-scoped servers in mcp.json._

#### Project skills

_None found (or no workspace open)._

#### User skills

- **detangle-codebase-skill-main** — `/Users/mgresham/.claude/skills/detangle-codebase-skill-main` — Review and, when explicitly authorized, reorganize a tangled codebase into a clear, coherent architecture without changing intended behavior. Use when a user invokes Detangle or asks to untangle a whole repository, not f

- **code-review** — `/Users/mgresham/.agents/skills/code-review` — Review code changes for correctness, security, performance, and code quality. Use when the user asks to review a diff, review code changes, review commits, or perform a code review. Input can be: (1) a text diff pasted d

- **comprehensive-review** — `/Users/mgresham/.agents/skills/comprehensive-review` — Comprehensive code review using parallel specialized subagents. If a PR URL is provided, fetches PR details and can post comments. If no PR is provided, reviews the diff between the current branch and its base branch plu

- **cross-review** — `/Users/mgresham/.agents/skills/cross-review` — Cross review code using a subagent with a specified model. Use when the user asks to review code changes AND specifies a model to use (e.g., 'review with opus', 'use sonnet to review', 'review changes with gemini'). The 

- **frontend-design** — `/Users/mgresham/.agents/skills/frontend-design` — Design distinctive, production-grade frontend interfaces — mockups as HTML pages or working application pages. Use when the user asks to design a web page, landing page, UI mockup, dashboard, application page, or any vis

- **init** — `/Users/mgresham/.agents/skills/init` — Use when the user asks to initialize a repo, create AGENTS.md, generate contributor guidelines, or set up agent-oriented documentation for a codebase.

- **plan** — `/Users/mgresham/.agents/skills/plan` — Planning agent for task breakdown and implementation planning. Use via spawn_subagent with skill='plan' when you need to explore a codebase and design an implementation approach before writing code.

- **playwright** — `/Users/mgresham/.agents/skills/playwright` — Browser automation with Playwright. Use when the user asks to test a website, take screenshots, check responsive design, test login flows, fill forms, check broken links, or automate any browser task.

- **research** — `/Users/mgresham/.agents/skills/research` — Fast agent specialized for exploring codebases and searching for code patterns. Use via spawn_subagent with skill='research' for read-only exploration tasks.

- **ruflo** — `/Users/mgresham/.agents/skills/ruflo` — Ruflo is a multi-agent orchestration platform for AI coding agents (Claude Code, Cursor, Codex, Copilot, Gemini, Amp, +12 more). Use this skill when the user wants to (1) install/init ruflo in a project, (2) run multi-ag

- **skill-creator** — `/Users/mgresham/.agents/skills/skill-creator` — Create new skills, modify and improve existing skills, and measure skill performance. Use when users want to create a skill from scratch, edit, or optimize an existing skill, run evals to test a skill, benchmark skill pe

- **task-observer** — `/Users/mgresham/.agents/skills/task-observer` — Monitors task execution for skill improvement opportunities. Use during ANY multi-step task, agentic workflow, or work session. Captures patterns, user corrections and methodology worth preserving as reusable skills. It

<!-- cloude-code-toolbox:mcp-skills-awareness-end -->
