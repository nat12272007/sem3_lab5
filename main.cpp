#include <algorithm>
#include <chrono>
#include <iostream>
#include <list>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <sys/select.h>
#include <termios.h>
#include <unistd.h>

using namespace std;

constexpr int WIDTH = 32, HEIGHT = 15;
constexpr int MAX_ALIENS = 20;
enum class Kind { Player, Alien, PlayerBullet, AlienBullet };
enum class Command { None, Left, Right, Fire, Pause, Quit };

int readAlienCount(istream& input, ostream& output) {
    while (true) {
        output << "Введите количество пришельцев (максимум "
               << MAX_ALIENS << "): " << flush;
        string line, token, extra;
        if (!getline(input, line)) return 0;
        istringstream parser(line);
        bool valid = (parser >> token) && !(parser >> extra);
        size_t start = valid && token[0] == '+' ? 1 : 0;
        int count = 0;
        if (start == token.size()) valid = false;
        for (size_t i = start; valid && i < token.size(); ++i) {
            if (token[i] < '0' || token[i] > '9') valid = false;
            else if (count <= MAX_ALIENS) count = count * 10 + token[i] - '0';
        }
        if (!valid || count < 1) {
            output << "Введите целое число от 1 до " << MAX_ALIENS << ".\n";
        } else if (count > MAX_ALIENS) {
            output << "Слишком много пришельцев, планета не выдерживает "
                   << "и сходит с орбиты. Пожалуйста, уменьшите их количество.\n";
        } else {
            return count;
        }
    }
}

class Terminal {
    termios old{};
    bool changed = false;
public:
    Terminal() {
        if (tcgetattr(STDIN_FILENO, &old) == 0) {
            termios raw = old;
            raw.c_lflag &= ~(ICANON | ECHO);
            changed = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
        }
        cout << "\033[2J\033[H";
    }
    ~Terminal() {
        if (changed) tcsetattr(STDIN_FILENO, TCSANOW, &old);
    }
    static void home() {
        cout << "\033[H";
    }
    static Command readCommand() {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(STDIN_FILENO, &set);
        timeval timeout{0, 0};
        if (select(STDIN_FILENO + 1, &set, nullptr, nullptr, &timeout) <= 0)
            return Command::None;
        unsigned char c;
        if (read(STDIN_FILENO, &c, 1) != 1) return Command::Quit;
        if (c == 27) {
            auto nextChar = []() -> int {
                fd_set f;
                FD_ZERO(&f);
                FD_SET(STDIN_FILENO, &f);
                timeval t{0, 30000};
                unsigned char ch;
                if (select(STDIN_FILENO + 1, &f, nullptr, nullptr, &t) > 0
                    && read(STDIN_FILENO, &ch, 1) == 1) return ch;
                return -1;
            };
            int prefix = nextChar();
            if (prefix == '[' || prefix == 'O') {
                int arrow = nextChar();
                if (arrow == 'D') return Command::Left;
                if (arrow == 'C') return Command::Right;
                return Command::None;
            }
            return Command::Quit;
        }
        if (c == ' ') return Command::Fire;
        if (c == 'p' || c == 'P') return Command::Pause;
        if (c == 27 || c == 'q' || c == 'Q') return Command::Quit;
        return Command::None;
    }
};

class Entities {
protected:
    int x, y, dx, dy, speed;
    char symbol;
    Kind kind;
    int oldX, oldY;
    bool alive = true;
public:
    Entities(int x, int y, int dx, int dy, int speed, char symbol, Kind kind)
        : x(x), y(y), dx(dx), dy(dy), speed(speed), symbol(symbol),
          kind(kind), oldX(x), oldY(y) {}
    virtual ~Entities() = default;
    virtual void update() = 0;
    int getX() const { return x; }
    int getY() const { return y; }
    char getSymbol() const { return symbol; }
    Kind getKind() const { return kind; }
    bool isAlive() const { return alive; }
    void destroy() { alive = false; }
    void remember() { oldX = x; oldY = y; }
    bool touches(const Entities& other) const {
        return (x == other.x && y == other.y)
            || (oldX == other.oldX && oldY == other.oldY)
            || (oldX == other.x && oldY == other.y
                && x == other.oldX && y == other.oldY);
    }
};

class Player : public Entities {
public:
    Player() : Entities(WIDTH / 2, HEIGHT - 1, 0, 0, 1, 'A', Kind::Player) {}
    void setDirection(int direction) { dx = direction; }
    void update() override {
        x = clamp(x + dx * speed, 0, WIDTH - 1);
    }
};

class Alien : public Entities {
public:
    Alien(int x, int y) : Entities(x, y, 1, 0, 1, 'M', Kind::Alien) {}
    void update() override {
        int next = x + dx * speed;
        if (next < 0 || next >= WIDTH) {
            ++y;
            dx = -dx;
        } else {
            x = next;
        }
    }
};

class Bullet : public Entities {
public:
    Bullet(int x, int y, bool fromPlayer)
        : Entities(x, y, 0, fromPlayer ? -1 : 1, 1,
                   fromPlayer ? '|' : 'v',
                   fromPlayer ? Kind::PlayerBullet : Kind::AlienBullet) {}
    void update() override { y += dy * speed; }
};

class Game {
    list<Entities*> objects;
    Player* player;
    int lives = 3, score = 0, tick = 0;
    bool gameOn = true, paused = false, won = false;
    bool quit = false;

    void damage(Entities* enemy) {
        enemy->destroy();
        if (lives > 0) --lives;
    }
    void collisions() {
        for (auto* shot : objects) {
            if (!shot->isAlive() || shot->getKind() != Kind::PlayerBullet)
                continue;
            for (auto* alien : objects) {
                if (alien->isAlive() && alien->getKind() == Kind::Alien
                    && shot->touches(*alien)) {
                    shot->destroy();
                    alien->destroy();
                    ++score;
                    break;
                }
            }
        }
        for (auto* object : objects) {
            if (!object->isAlive()) continue;
            if (object->getKind() == Kind::Alien) {
                if (object->getY() >= HEIGHT - 1 || object->touches(*player))
                    damage(object);
            } else if (object->getKind() == Kind::AlienBullet
                       && object->touches(*player)) {
                damage(object);
            }
            if (object->getKind() != Kind::Player
                && (object->getY() < 0 || object->getY() >= HEIGHT))
                object->destroy();
        }
    }
    void cleanup() {
        for (auto it = objects.begin(); it != objects.end();) {
            if (!(*it)->isAlive()) {
                delete *it;
                it = objects.erase(it);
            } else {
                ++it;
            }
        }
    }
    void apply(Command command) {
        player->setDirection(0);
        if (command == Command::Quit) {
            gameOn = false;
            quit = true;
        } else if (command == Command::Pause) {
            paused = !paused;
        } else if (!paused) {
            if (command == Command::Left) player->setDirection(-1);
            if (command == Command::Right) player->setDirection(1);
            if (command == Command::Fire)
                objects.push_back(new Bullet(player->getX(), player->getY(), true));
        }
    }
    void input() {
        this_thread::sleep_for(chrono::milliseconds(200));
        apply(Terminal::readCommand());
    }
    void draw() const {
        vector<string> board(HEIGHT, string(WIDTH, ' '));
        for (auto* object : objects) {
            int x = object->getX(), y = object->getY();
            if (object->isAlive() && x >= 0 && x < WIDTH && y >= 0 && y < HEIGHT)
                board[y][x] = object->getSymbol();
        }
        board[player->getY()][player->getX()] = player->getSymbol();
        Terminal::home();
        cout << "ЗАЩИТА ЗЕМЛИ\nЖизни: " << lives << "  Счёт: " << score << "    \n";
        cout << '+' << string(WIDTH, '-') << "+\n";
        for (const auto& row : board) cout << '|' << row << "|\n";
        cout << '+' << string(WIDTH, '-') << "+\n";
        cout << "Стрелки: движение  Пробел: выстрел\n";
        cout << "P: пауза/продолжение  Q/Esc: выход\n";
        string status = quit ? "Выход из игры" : lives == 0 ? "Земля захвачена("
                      : won ? "Земля в бзопасности |(^.^)/" : paused ? "Таймаут" : "Пришельцы наступают!";
        cout << status << "                              \n" << flush;
    }
    void update() {
        if (!gameOn || paused) return;
        ++tick;
        for (auto* object : objects) object->remember();
        for (auto* object : objects) object->update();
        collisions();
        cleanup();

        vector<Entities*> aliens;
        for (auto* object : objects)
            if (object->getKind() == Kind::Alien) aliens.push_back(object);
        if (lives == 0 || aliens.empty()) {
            won = lives > 0 && aliens.empty();
            gameOn = false;
        } else if (tick % 6 == 0) {
            auto* alien = aliens[(tick / 6 - 1) % aliens.size()];
            objects.push_back(new Bullet(alien->getX(), alien->getY(), false));
        }
    }
    int initialAliens = 0;
    friend int runTests();
public:
    explicit Game(int alienCount) : player(new Player()) {
        objects.push_back(player);
        initialAliens = clamp(alienCount, 0, MAX_ALIENS);
        for (int i = 0; i < initialAliens; ++i) {
            int x = 3 + (i % 5) * 6;
            int y = 1 + (i / 5) * 2;
            objects.push_back(new Alien(x, y));
        }
    }
    Game(const Game&) = delete;
    Game& operator=(const Game&) = delete;
    ~Game() {
        for (auto* object : objects) delete object;
    }
    void run() {
        draw();
        while (gameOn) {
            input();
            draw();
            update();
        }
        draw();
    }
};

int runTests() {
    int passed = 0, total = 0;
    auto check = [&](bool result, const string& name) {
        ++total;
        if (result) ++passed;
        cout << (result ? "[ПРОЙДЕН] " : "[ОШИБКА] ") << name << '\n';
    };
    {
        Game g(8);
        check(g.lives == 3 && g.initialAliens == 8 && g.objects.size() == 9,
              "Начальное состояние");
        g.apply(Command::Left); g.update();
        check(g.player->getX() == WIDTH / 2 - 1, "Движение влево");
        g.apply(Command::Right); g.update();
        check(g.player->getX() == WIDTH / 2, "Движение вправо");
        g.apply(Command::Pause);
        int tick = g.tick;
        g.update();
        check(g.paused && g.tick == tick, "Пауза");
    }
    {
        Player p;
        p.setDirection(-1);
        for (int i = 0; i < WIDTH; ++i) p.update();
        bool left = p.getX() == 0;
        p.setDirection(1);
        for (int i = 0; i < WIDTH; ++i) p.update();
        check(left && p.getX() == WIDTH - 1, "Границы движения игрока");
        Alien a(WIDTH - 1, 1);
        a.update();
        bool down = a.getY() == 2 && a.getX() == WIDTH - 1;
        a.update();
        check(down && a.getX() == WIDTH - 2, "Разворот пришельца у стены");
    }
    {
        Game g(0);
        g.initialAliens = 1;
        g.objects.push_back(new Alien(g.player->getX() - 1, HEIGHT - 2));
        g.apply(Command::Fire); g.update();
        check(g.score == 1 && g.lives == 3 && g.won && !g.gameOn,
              "Выстрел игрока и победа");
    }
    {
        Game g(0);
        g.objects.push_back(new Alien(0, 1));
        g.objects.push_back(new Bullet(g.player->getX(), HEIGHT - 2, false));
        g.update();
        check(g.lives == 2 && g.objects.size() == 2, "Попадание пули пришельца");
    }
    {
        Game g(0);
        g.objects.push_back(new Alien(WIDTH - 1, HEIGHT - 2));
        g.update();
        check(g.lives == 2 && g.objects.size() == 1, "Пришелец достиг земли");
        check(g.won && !g.gameOn, "Победа с оставшимися жизнями");
    }
    {
        Game g(0);
        g.objects.push_back(new Alien(g.player->getX() - 1, HEIGHT - 1));
        g.update();
        check(g.lives == 2 && g.objects.size() == 1, "Столкновение с игроком отнимает одну жизнь");
    }
    {
        Game g(0);
        for (int i = 0; i < 3; ++i)
            g.objects.push_back(new Bullet(g.player->getX(), HEIGHT - 2, false));
        g.update();
        check(g.lives == 0 && !g.gameOn && !g.won, "Поражение при потере трёх жизней");
    }
    {
        Game g(0);
        g.objects.push_back(new Alien(0, 1));
        g.objects.push_back(new Bullet(0, 0, true));
        g.update();
        check(g.objects.size() == 2, "Удаление пули за пределами поля");
        for (int i = 1; i < 6; ++i) g.update();
        bool spawned = false;
        for (auto* object : g.objects)
            if (object->getKind() == Kind::AlienBullet) spawned = true;
        check(spawned, "Выстрел пришельца каждые шесть шагов");
        g.apply(Command::Quit);
        check(!g.gameOn && g.quit, "Выход из игры");
    }
    {
        Game g(1);
        check(g.initialAliens == 1 && g.objects.size() == 2,
              "Минимальное количество пришельцев");
    }
    {
        Game g(MAX_ALIENS);
        set<pair<int, int>> positions;
        bool inside = true;
        for (auto* object : g.objects) {
            if (object->getKind() != Kind::Alien) continue;
            int x = object->getX(), y = object->getY();
            positions.emplace(x, y);
            inside = inside && x >= 0 && x < WIDTH && y >= 0 && y < HEIGHT - 1;
        }
        check(g.initialAliens == MAX_ALIENS && g.objects.size() == 21
              && positions.size() == MAX_ALIENS && inside,
              "20 пришельцев на разных клетках поля");
    }
    {
        istringstream in("21\n20\n");
        ostringstream out;
        int count = readAlienCount(in, out);
        string message = out.str();
        size_t first = message.find("Введите количество пришельцев");
        check(count == 20
              && message.find("планета не выдерживает") != string::npos
              && message.find("Введите количество пришельцев", first + 1)
                 != string::npos, "Повторный ввод после превышения максимума");
    }
    {
        istringstream in("0\n-2\nabc\n1.5\n\n1\n");
        ostringstream out;
        check(readAlienCount(in, out) == 1
              && out.str().find("Введите целое число") != string::npos,
              "Повторный ввод после некорректных значений");
    }
    {
        istringstream in("999999999999999999999999999999\n7\n");
        ostringstream out;
        check(readAlienCount(in, out) == 7
              && out.str().find("Слишком много пришельцев") != string::npos,
              "Проверка очень большого числа");
    }
    {
        istringstream in("");
        ostringstream out;
        check(readAlienCount(in, out) == 0, "Завершение при закрытии ввода");
    }
    cout << "Пройдено тестов: " << passed << "/" << total << '\n';
    return passed == total ? 0 : 1;
}

int main(int argc, char* argv[]) {
    if (argc > 1 && string(argv[1]) == "--test") return runTests();
    int alienCount = readAlienCount(cin, cout);
    if (alienCount == 0) return 0;
    Terminal terminal;
    Game game(alienCount);
    game.run();
    return 0;
}
