#if __cplusplus < 201703L
#error "This program requires C++17 or later. Compile with: g++ -std=c++20 main.cpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

static std::string trim(std::string_view sv) {
    size_t start = 0;
    size_t end = sv.size();

    while (start < end && std::isspace(static_cast<unsigned char>(sv[start]))) {
        ++start;
    }
    while (end > start && std::isspace(static_cast<unsigned char>(sv[end - 1]))) {
        --end;
    }

    return std::string(sv.substr(start, end - start));
}

static std::string toLowerCopy(std::string_view sv) {
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

static std::optional<std::pair<std::string, std::string>> splitOnce(std::string_view sv, char delimiter) {
    const size_t pos = sv.find(delimiter);
    if (pos == std::string_view::npos) {
        return std::nullopt;
    }
    return std::make_pair(std::string(sv.substr(0, pos)), std::string(sv.substr(pos + 1)));
}

static bool tryParseFiniteDouble(const std::string& token, double& outValue) {
    if (token.empty()) {
        return false;
    }
    try {
        size_t charsUsed = 0;
        const double value = std::stod(token, &charsUsed);
        if (charsUsed != token.size() || !std::isfinite(value)) {
            return false;
        }
        outValue = value;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

static bool tryParsePositiveFiniteAmount(const std::string& token, double& outValue) {
    double value = 0.0;
    if (!tryParseFiniteDouble(token, value) || value <= 0.0) {
        return false;
    }
    outValue = value;
    return true;
}

static std::string currentUtcTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t rawTime = std::chrono::system_clock::to_time_t(now);

    std::tm utcTm{};
#if defined(_WIN32)
    gmtime_s(&utcTm, &rawTime);
#else
    gmtime_r(&rawTime, &utcTm);
#endif

    std::ostringstream oss;
    oss << std::put_time(&utcTm, "%Y-%m-%d %H:%M:%S") << " UTC";
    return oss.str();
}

struct Transaction {
    std::string category;
    double amount;
    std::string timestamp;
};

class ExpenseTracker {
public:
    void registerCategory(const std::string& categoryName) {
        if (!categoryExists(categoryName)) {
            categoryOrder.push_back(categoryName);
            categoryTotals[categoryName] = 0.0;
        }
    }

    bool categoryExists(const std::string& categoryName) const {
        return categoryTotals.find(categoryName) != categoryTotals.end();
    }

    void setCategoryTotal(const std::string& categoryName, double value) {
        if (categoryExists(categoryName)) {
            categoryTotals[categoryName] = value;
        }
    }

    double getCategoryTotal(const std::string& categoryName) const {
        return categoryTotals.at(categoryName);
    }

    void addTransaction(const std::string& categoryName, double amount) {
        categoryTotals[categoryName] += amount;
        history.push_back(Transaction{categoryName, amount, currentUtcTimestamp()});
    }

    void restoreTransaction(const Transaction& transaction) {
        history.push_back(transaction);
    }

    void resetAll() {
        for (auto& [categoryName, total] : categoryTotals) {
            total = 0.0;
        }
        history.clear();
    }

    double totalSum() const {
        double sum = 0.0;
        for (const auto& [categoryName, total] : categoryTotals) {
            sum += total;
        }
        return sum;
    }

    std::vector<std::pair<std::string, double>> sortedTotalsDescending() const {
        std::vector<std::pair<std::string, double>> rows;
        rows.reserve(categoryOrder.size());

        for (const auto& categoryName : categoryOrder) {
            rows.emplace_back(categoryName, categoryTotals.at(categoryName));
        }

        std::stable_sort(rows.begin(), rows.end(),
                          [](const auto& a, const auto& b) { return a.second > b.second; });

        return rows;
    }

    const std::vector<Transaction>& getHistory() const {
        return history;
    }

    const std::vector<std::string>& getCategoryOrder() const {
        return categoryOrder;
    }

private:
    std::unordered_map<std::string, double> categoryTotals;
    std::vector<std::string> categoryOrder;
    std::vector<Transaction> history;
};

namespace persistence {

constexpr const char* DATA_FILE_NAME = "finance_data.txt";

enum class Section { NONE, CATEGORIES, TOTALS, TRANSACTIONS };

bool fileExists(const std::string& path) {
    std::ifstream file(path);
    return file.good();
}

void warnSkippedLine(std::size_t lineNo, const std::string& reason) {
    std::cerr << "[warn] line " << lineNo << ": " << reason << "\n";
}

std::optional<Section> sectionHeaderFor(const std::string& line) {
    if (line == "CATEGORIES") return Section::CATEGORIES;
    if (line == "TOTALS") return Section::TOTALS;
    if (line == "TRANSACTIONS") return Section::TRANSACTIONS;
    return std::nullopt;
}

void applyCategoryLine(ExpenseTracker& tracker, const std::string& line) {
    tracker.registerCategory(line);
}

void applyTotalsLine(ExpenseTracker& tracker, const std::string& line, std::size_t lineNo) {
    const auto parts = splitOnce(line, ':');
    if (!parts) {
        warnSkippedLine(lineNo, "malformed TOTALS entry: " + line);
        return;
    }

    const std::string categoryName = trim(parts->first);
    const std::string amountText = trim(parts->second);

    if (!tracker.categoryExists(categoryName)) {
        warnSkippedLine(lineNo, "total refers to unknown category '" + categoryName + "'");
        return;
    }

    double amount = 0.0;
    if (!tryParseFiniteDouble(amountText, amount)) {
        warnSkippedLine(lineNo, "invalid total value: " + line);
        return;
    }

    tracker.setCategoryTotal(categoryName, amount);
}

void applyTransactionLine(ExpenseTracker& tracker, const std::string& line, std::size_t lineNo) {
    const auto outer = splitOnce(line, '|');
    if (!outer) {
        warnSkippedLine(lineNo, "malformed transaction: " + line);
        return;
    }

    const auto inner = splitOnce(outer->first, ',');
    if (!inner) {
        warnSkippedLine(lineNo, "malformed transaction: " + line);
        return;
    }

    const std::string categoryName = trim(inner->first);
    const std::string amountText = trim(inner->second);
    const std::string timestamp = trim(outer->second);

    if (!tracker.categoryExists(categoryName)) {
        warnSkippedLine(lineNo, "transaction has unknown category '" + categoryName + "'");
        return;
    }

    double amount = 0.0;
    if (!tryParseFiniteDouble(amountText, amount)) {
        warnSkippedLine(lineNo, "invalid transaction amount: " + line);
        return;
    }

    tracker.restoreTransaction(Transaction{categoryName, amount, timestamp});
}

void loadFromFile(ExpenseTracker& tracker, const std::string& path) {
    std::ifstream input(path);
    if (!input.is_open()) {
        std::cerr << "[warn] could not open " << path << " for reading\n";
        return;
    }

    Section currentSection = Section::NONE;
    std::string rawLine;
    std::size_t lineNo = 0;

    while (std::getline(input, rawLine)) {
        ++lineNo;
        const std::string line = trim(rawLine);

        if (line.empty()) {
            continue;
        }

        if (const auto header = sectionHeaderFor(line)) {
            currentSection = *header;
            continue;
        }

        switch (currentSection) {
            case Section::CATEGORIES:
                applyCategoryLine(tracker, line);
                break;
            case Section::TOTALS:
                applyTotalsLine(tracker, line, lineNo);
                break;
            case Section::TRANSACTIONS:
                applyTransactionLine(tracker, line, lineNo);
                break;
            case Section::NONE:
                warnSkippedLine(lineNo, "data before any section header: " + line);
                break;
        }
    }
}

void saveToFile(const ExpenseTracker& tracker, const std::string& path) {
    std::ofstream output(path, std::ios::trunc);
    if (!output.is_open()) {
        std::cerr << "[error] could not open " << path << " for writing, state not saved\n";
        return;
    }

    output << std::fixed << std::setprecision(2);

    output << "CATEGORIES\n";
    for (const auto& categoryName : tracker.getCategoryOrder()) {
        output << categoryName << "\n";
    }
    output << "\n";

    output << "TOTALS\n";
    for (const auto& categoryName : tracker.getCategoryOrder()) {
        output << categoryName << ":" << tracker.getCategoryTotal(categoryName) << "\n";
    }
    output << "\n";

    output << "TRANSACTIONS\n";
    for (const auto& transaction : tracker.getHistory()) {
        output << transaction.category << "," << transaction.amount
               << "|" << transaction.timestamp << "\n";
    }
}

}

namespace cli {

constexpr const char* CURRENCY_SYMBOL = "\u20B9";

void printShowTable(const ExpenseTracker& tracker) {
    const auto rows = tracker.sortedTotalsDescending();

    std::cout << "--------------------------------\n";
    std::cout << std::left << std::setw(16) << "Category" << "| Total (" << CURRENCY_SYMBOL << ")\n";
    std::cout << "--------------------------------\n";

    std::cout << std::fixed << std::setprecision(2);
    for (const auto& [categoryName, total] : rows) {
        std::cout << std::left << std::setw(16) << categoryName << "| " << total << "\n";
    }
}

void printTotal(const ExpenseTracker& tracker) {
    std::cout << std::fixed << std::setprecision(2);
    std::cout << "Total Expenses: " << CURRENCY_SYMBOL << tracker.totalSum() << "\n";
}

void printHistory(const ExpenseTracker& tracker) {
    const auto& history = tracker.getHistory();
    if (history.empty()) {
        std::cout << "(no transactions yet)\n";
        return;
    }

    std::cout << std::fixed << std::setprecision(2);
    for (const auto& transaction : history) {
        std::cout << transaction.timestamp << " | " << std::left << std::setw(12) << transaction.category
                  << " | " << CURRENCY_SYMBOL << transaction.amount << "\n";
    }
}

void runInitialSetup(ExpenseTracker& tracker) {
    std::cout << "No existing data file found.\n";
    std::cout << "Enter allowed categories (comma-separated): ";

    std::string line;
    std::getline(std::cin, line);

    std::unordered_set<std::string> seenCategories;
    std::istringstream categoryStream(line);
    std::string rawCategory;

    while (std::getline(categoryStream, rawCategory, ',')) {
        const std::string categoryName = trim(rawCategory);

        if (categoryName.empty()) {
            continue;
        }
        if (seenCategories.count(categoryName)) {
            std::cerr << "[warn] duplicate category '" << categoryName << "' ignored\n";
            continue;
        }

        seenCategories.insert(categoryName);
        tracker.registerCategory(categoryName);
    }

    if (tracker.getCategoryOrder().empty()) {
        std::cerr << "[warn] no valid categories entered, 'add' will reject everything until categories exist\n";
    }
}

void handleAdd(ExpenseTracker& tracker, std::istringstream& args) {
    std::string categoryName;
    std::string amountText;
    std::string unexpectedExtraArg;

    if (!(args >> categoryName)) {
        std::cout << "Error: missing category. Usage: add <category> <amount>\n";
        return;
    }
    if (!(args >> amountText)) {
        std::cout << "Error: missing amount. Usage: add <category> <amount>\n";
        return;
    }
    if (args >> unexpectedExtraArg) {
        std::cout << "Error: too many arguments. Usage: add <category> <amount>\n";
        return;
    }
    if (!tracker.categoryExists(categoryName)) {
        std::cout << "Error: unknown category '" << categoryName << "'\n";
        return;
    }

    double amount = 0.0;
    if (!tryParsePositiveFiniteAmount(amountText, amount)) {
        std::cout << "Error: amount must be a positive, finite number\n";
        return;
    }

    tracker.addTransaction(categoryName, amount);
    std::cout << "Added: " << categoryName << " " << CURRENCY_SYMBOL
               << std::fixed << std::setprecision(2) << amount << "\n";
}

bool dispatchCommand(ExpenseTracker& tracker, const std::string& line) {
    std::istringstream args(line);
    std::string rawCommand;
    args >> rawCommand;
    const std::string command = toLowerCopy(rawCommand);

    if (command == "add") {
        handleAdd(tracker, args);
    } else if (command == "show") {
        printShowTable(tracker);
    } else if (command == "total") {
        printTotal(tracker);
    } else if (command == "history") {
        printHistory(tracker);
    } else if (command == "reset") {
        tracker.resetAll();
        std::cout << "All totals and history have been reset.\n";
    } else if (command == "exit") {
        return false;
    } else {
        std::cout << "Unknown command: '" << rawCommand
                   << "'. Valid commands: add, show, total, history, reset, exit\n";
    }

    return true;
}

void runCommandLoop(ExpenseTracker& tracker) {
    std::cout << "\nFinance Tracker ready. Commands: add, show, total, history, reset, exit\n";

    std::string line;
    while (true) {
        std::cout << "> ";

        if (!std::getline(std::cin, line)) {
            std::cout << "\n[EOF received, saving and exiting]\n";
            break;
        }

        const std::string trimmedLine = trim(line);
        if (trimmedLine.empty()) {
            continue;
        }
        if (!dispatchCommand(tracker, trimmedLine)) {
            break;
        }
    }
}

}

int main() {
    ExpenseTracker tracker;
    const std::string dataFile = persistence::DATA_FILE_NAME;

    if (persistence::fileExists(dataFile)) {
        persistence::loadFromFile(tracker, dataFile);
        std::cout << "Loaded existing data from " << dataFile << "\n";
    } else {
        cli::runInitialSetup(tracker);
    }

    cli::runCommandLoop(tracker);

    persistence::saveToFile(tracker, dataFile);
    std::cout << "State saved to " << dataFile << ". Goodbye!\n";

    return 0;
}