CXX      = g++
CXXFLAGS = -std=c++17 -O2 -Wall
LDFLAGS  = -lpthread
TARGET   = marketos
SRC      = main.cpp

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(SRC)
	$(CXX) $(CXXFLAGS) -o $(TARGET) $(SRC) $(LDFLAGS)
	@echo ""
	@echo "  Build successful: ./$(TARGET)"
	@echo "  Run:  ./$(TARGET)"
	@echo "  Open: http://localhost:8080"
	@echo ""

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(TARGET) *.json
