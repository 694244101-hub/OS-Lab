#include <iostream>
#include <thread>
#include <mutex>
#include <chrono> 

int balance = 100; 
std::mutex mtx;    


void deposit(int amount) {
    for (int i = 0; i < 5; i++) {
        {
            std::lock_guard<std::mutex> lock(mtx); 
            balance += amount;                     
            std::cout << "Deposited " << amount << " | Balance = " << balance << "\n";
        } 
        std::this_thread::sleep_for(std::chrono::milliseconds(100)); 
    }
}


void withdraw(int amount) {
    for (int i = 0; i < 5; i++) {
        {
            std::lock_guard<std::mutex> lock(mtx); 
            if (balance >= amount) {
                balance -= amount; 
                std::cout << "Withdrew " << amount << " | Balance = " << balance << "\n";
            } else {
                std::cout << "Withdrawal failed: insufficient funds!\n";
            }
        } 
        std::this_thread::sleep_for(std::chrono::milliseconds(120)); 
    }
}

int main() {
    std::thread t1(deposit, 50);  
    std::thread t2(withdraw, 30);
    t1.join(); 
    t2.join(); 
    std::cout << "Final balance = " << balance << "\n"; 
    return 0; 
}